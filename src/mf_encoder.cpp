#ifdef _WIN32

#include "mf_encoder.h"

// Define the Media Foundation and codec API GUIDs in this file, so that no
// import library of Media Foundation is linked (mfplat.dll is loaded at run time).
#include <initguid.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <codecapi.h>
#include <strmif.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mftransform.h>
#include <wrl/client.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>

using Microsoft::WRL::ComPtr;

namespace playtrail {

namespace {

// Media Foundation entry points, loaded once from mfplat.dll.
struct MfPlat {
	HRESULT(WINAPI *Startup)(ULONG, DWORD) = nullptr;
	HRESULT(WINAPI *TEnumEx)(GUID, UINT32, const MFT_REGISTER_TYPE_INFO *, const MFT_REGISTER_TYPE_INFO *, IMFActivate ***, UINT32 *) = nullptr;
	HRESULT(WINAPI *CreateMediaType)(IMFMediaType **) = nullptr;
	HRESULT(WINAPI *CreateSample)(IMFSample **) = nullptr;
	HRESULT(WINAPI *CreateMemoryBuffer)(DWORD, IMFMediaBuffer **) = nullptr;
	bool loaded = false;
	bool started = false;
};

MfPlat &mf() {
	static MfPlat plat;
	static std::once_flag once;
	std::call_once(once, [] {
		HMODULE module = LoadLibraryW(L"mfplat.dll");
		if (module == nullptr) {
			return;
		}
		plat.Startup = reinterpret_cast<decltype(plat.Startup)>(reinterpret_cast<void *>(GetProcAddress(module, "MFStartup")));
		plat.TEnumEx = reinterpret_cast<decltype(plat.TEnumEx)>(reinterpret_cast<void *>(GetProcAddress(module, "MFTEnumEx")));
		plat.CreateMediaType = reinterpret_cast<decltype(plat.CreateMediaType)>(reinterpret_cast<void *>(GetProcAddress(module, "MFCreateMediaType")));
		plat.CreateSample = reinterpret_cast<decltype(plat.CreateSample)>(reinterpret_cast<void *>(GetProcAddress(module, "MFCreateSample")));
		plat.CreateMemoryBuffer = reinterpret_cast<decltype(plat.CreateMemoryBuffer)>(reinterpret_cast<void *>(GetProcAddress(module, "MFCreateMemoryBuffer")));
		plat.loaded = plat.Startup && plat.TEnumEx && plat.CreateMediaType && plat.CreateSample && plat.CreateMemoryBuffer;
		// MFStartup is reference counted and process-wide; it is never undone
		// (MFShutdown at exit could block, rule 2).
		plat.started = plat.loaded && SUCCEEDED(plat.Startup(MF_VERSION, MFSTARTUP_LITE));
	});
	return plat;
}

godot::String hr_text(const char *p_what, HRESULT p_hr) {
	char buffer[96];
	std::snprintf(buffer, sizeof(buffer), "%s failed (0x%08lx)", p_what, static_cast<unsigned long>(p_hr));
	return godot::String(buffer);
}

// The H.264 encoders Windows offers for NV12 input, hardware ones first if asked.
UINT32 enumerate(bool p_hardware, IMFActivate ***r_activates) {
	MFT_REGISTER_TYPE_INFO input = { MFMediaType_Video, MFVideoFormat_NV12 };
	MFT_REGISTER_TYPE_INFO output = { MFMediaType_Video, MFVideoFormat_H264 };
	const UINT32 flags = MFT_ENUM_FLAG_SORTANDFILTER | (p_hardware ? MFT_ENUM_FLAG_HARDWARE : MFT_ENUM_FLAG_SYNCMFT);
	UINT32 count = 0;
	*r_activates = nullptr;
	if (FAILED(mf().TEnumEx(MFT_CATEGORY_VIDEO_ENCODER, flags, &input, &output, r_activates, &count))) {
		return 0;
	}
	return count;
}

void release_activates(IMFActivate **p_activates, UINT32 p_count) {
	for (UINT32 i = 0; i < p_count; i++) {
		p_activates[i]->Release();
	}
	CoTaskMemFree(p_activates);
}

// IID of ICodecAPI, spelled out: MinGW declares the interface without its
// IID (__uuidof), and MSVC would need strmiids.lib for IID_ICodecAPI.
const IID IID_CODEC_API = { 0x901db4c7, 0x31ce, 0x41a2, { 0x85, 0xdc, 0x8f, 0xa0, 0xbf, 0x41, 0xb8, 0xda } };

void set_codec_value(ICodecAPI *p_api, const GUID &p_key, ULONG p_value) {
	VARIANT v;
	std::memset(&v, 0, sizeof(v)); // VariantInit would need oleaut32
	v.vt = VT_UI4;
	v.ulVal = p_value;
	p_api->SetValue(&p_key, &v); // best effort: not every encoder supports every setting
}

} // namespace

struct MfEncoder::State {
	ComPtr<IMFTransform> transform;
	ComPtr<IMFMediaEventGenerator> events; // asynchronous (hardware) encoders only
	ComPtr<ICodecAPI> codec; // settings, and key frames on demand
	int64_t last_keyframe_request_usec = INT64_MIN;
	bool async = false;
	bool hardware = false;
	bool com_initialized = false;
	int pending_input_requests = 0;
	DWORD output_buffer_size = 0;
	bool provides_samples = false;
	Config config;
	int64_t base_usec = INT64_MIN;
	std::vector<uint8_t> sequence_header; // SPS + PPS, Annex B
};

MfEncoder::MfEncoder() :
		state(std::make_unique<State>()) {
}

MfEncoder::~MfEncoder() {
	close();
}

godot::String MfEncoder::name() const {
	return state->hardware ? "mf_hardware" : "mf_software";
}

bool MfEncoder::is_available(godot::String &r_reason) {
	if (!mf().started) {
		r_reason = "Media Foundation is not available on this Windows";
		return false;
	}
	IMFActivate **activates = nullptr;
	UINT32 count = enumerate(true, &activates);
	if (count == 0) {
		count = enumerate(false, &activates);
	}
	if (activates != nullptr) {
		release_activates(activates, count);
	}
	if (count == 0) {
		r_reason = "no H.264 encoder in Media Foundation";
		return false;
	}
	r_reason = "";
	return true;
}

bool MfEncoder::open(const Config &p_config, godot::String &r_error) {
	close();
	State &s = *state;
	s.config = p_config;
	if (!mf().started) {
		r_error = "Media Foundation is not available";
		return false;
	}
	// Called on the encoder thread: Media Foundation needs COM there.
	const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	s.com_initialized = SUCCEEDED(co);

	for (int pass = 0; pass < 2 && !s.transform; pass++) {
		const bool hardware = pass == 0;
		IMFActivate **activates = nullptr;
		const UINT32 count = enumerate(hardware, &activates);
		for (UINT32 i = 0; i < count && !s.transform; i++) {
			ComPtr<IMFTransform> transform;
			if (FAILED(activates[i]->ActivateObject(IID_PPV_ARGS(&transform)))) {
				continue;
			}
			ComPtr<IMFAttributes> attributes;
			UINT32 is_async = 0;
			if (SUCCEEDED(transform->GetAttributes(&attributes)) && attributes) {
				attributes->GetUINT32(MF_TRANSFORM_ASYNC, &is_async);
				if (is_async) {
					attributes->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
				}
				attributes->SetUINT32(MF_LOW_LATENCY, TRUE);
			}

			// Output type first (H.264), then input type (NV12).
			ComPtr<IMFMediaType> output;
			ComPtr<IMFMediaType> input;
			if (FAILED(mf().CreateMediaType(&output)) || FAILED(mf().CreateMediaType(&input))) {
				continue;
			}
			output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
			output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
			output->SetUINT32(MF_MT_AVG_BITRATE, UINT32(p_config.max_bitrate_kbps) * 1000);
			MFSetAttributeSize(output.Get(), MF_MT_FRAME_SIZE, UINT32(p_config.width), UINT32(p_config.height));
			MFSetAttributeRatio(output.Get(), MF_MT_FRAME_RATE, UINT32(p_config.fps), 1);
			MFSetAttributeRatio(output.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
			output->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
			output->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_Main);
			input->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
			input->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
			MFSetAttributeSize(input.Get(), MF_MT_FRAME_SIZE, UINT32(p_config.width), UINT32(p_config.height));
			MFSetAttributeRatio(input.Get(), MF_MT_FRAME_RATE, UINT32(p_config.fps), 1);
			MFSetAttributeRatio(input.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
			input->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);

			// Bitrate cap, a key frame every interval, no B frames, low latency.
			ComPtr<ICodecAPI> codec;
			if (SUCCEEDED(transform->QueryInterface(IID_CODEC_API, reinterpret_cast<void **>(codec.GetAddressOf()))) && codec) {
				set_codec_value(codec.Get(), CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_CBR);
				set_codec_value(codec.Get(), CODECAPI_AVEncCommonMeanBitRate, ULONG(p_config.max_bitrate_kbps) * 1000);
				set_codec_value(codec.Get(), CODECAPI_AVEncMPVGOPSize, ULONG(std::max(1, p_config.fps * p_config.keyframe_interval_msec / 1000)));
				set_codec_value(codec.Get(), CODECAPI_AVEncMPVDefaultBPictureCount, 0);
				set_codec_value(codec.Get(), CODECAPI_AVLowLatencyMode, 1);
			}
			if (FAILED(transform->SetOutputType(0, output.Get(), 0)) || FAILED(transform->SetInputType(0, input.Get(), 0))) {
				activates[i]->ShutdownObject();
				continue;
			}
			MFT_OUTPUT_STREAM_INFO info = {};
			transform->GetOutputStreamInfo(0, &info);
			s.provides_samples = (info.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
			s.output_buffer_size = std::max<DWORD>(info.cbSize, DWORD(p_config.width) * DWORD(p_config.height) * 2);
			if (is_async && FAILED(transform.As(&s.events))) {
				activates[i]->ShutdownObject();
				continue;
			}
			// The parameter sets, if the encoder publishes them already.
			ComPtr<IMFMediaType> current;
			UINT32 header_size = 0;
			if (SUCCEEDED(transform->GetOutputCurrentType(0, &current)) && SUCCEEDED(current->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &header_size)) && header_size > 0) {
				s.sequence_header.resize(header_size);
				current->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, s.sequence_header.data(), header_size, nullptr);
			}
			transform->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
			transform->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
			s.transform = transform;
			s.codec = codec;
			s.async = is_async != 0;
			s.hardware = hardware;
		}
		if (activates != nullptr) {
			release_activates(activates, count);
		}
	}
	if (!s.transform) {
		r_error = "no Media Foundation H.264 encoder accepted the format";
		return false;
	}
	s.base_usec = INT64_MIN;
	s.last_keyframe_request_usec = INT64_MIN;
	s.pending_input_requests = 0;
	return true;
}

namespace {

// Pulls every picture the encoder has ready. Returns false on a real error.
bool drain(IMFTransform *p_transform, MfEncoder *, bool p_provides_samples, DWORD p_buffer_size, int64_t p_base_usec,
		std::vector<uint8_t> &r_sequence_header, std::vector<Encoder::Output> &r_outputs, godot::String &r_error, bool p_once) {
	while (true) {
		MFT_OUTPUT_DATA_BUFFER output = {};
		ComPtr<IMFSample> sample;
		if (!p_provides_samples) {
			ComPtr<IMFMediaBuffer> buffer;
			if (FAILED(mf().CreateSample(&sample)) || FAILED(mf().CreateMemoryBuffer(p_buffer_size, &buffer))) {
				r_error = "cannot allocate an output sample";
				return false;
			}
			sample->AddBuffer(buffer.Get());
			output.pSample = sample.Get();
		}
		DWORD status = 0;
		const HRESULT hr = p_transform->ProcessOutput(0, 1, &output, &status);
		if (output.pEvents) {
			output.pEvents->Release();
		}
		if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
			return true;
		}
		if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
			// The encoder changed its output type (it now knows the parameter sets).
			ComPtr<IMFMediaType> type;
			if (SUCCEEDED(p_transform->GetOutputAvailableType(0, 0, &type))) {
				p_transform->SetOutputType(0, type.Get(), 0);
				UINT32 size = 0;
				if (SUCCEEDED(type->GetBlobSize(MF_MT_MPEG_SEQUENCE_HEADER, &size)) && size > 0) {
					r_sequence_header.resize(size);
					type->GetBlob(MF_MT_MPEG_SEQUENCE_HEADER, r_sequence_header.data(), size, nullptr);
				}
			}
			continue;
		}
		if (FAILED(hr)) {
			r_error = hr_text("ProcessOutput", hr);
			return false;
		}
		IMFSample *produced = output.pSample;
		ComPtr<IMFMediaBuffer> contiguous;
		if (produced != nullptr && SUCCEEDED(produced->ConvertToContiguousBuffer(&contiguous))) {
			BYTE *data = nullptr;
			DWORD length = 0;
			if (SUCCEEDED(contiguous->Lock(&data, nullptr, &length))) {
				Encoder::Output out;
				LONGLONG time = 0;
				produced->GetSampleTime(&time);
				out.pts_usec = p_base_usec + time / 10;
				// A key frame is an IDR picture: read it from the stream, since
				// not every encoder flags its samples.
				UINT32 clean_point = 0;
				bool has_sps = false;
				bool has_idr = false;
				for (DWORD i = 0; i + 3 < length; i++) {
					if (data[i] == 0 && data[i + 1] == 0 && data[i + 2] == 1) {
						const int nal_type = data[i + 3] & 0x1f;
						has_sps = has_sps || nal_type == 7;
						has_idr = has_idr || nal_type == 5;
					}
				}
				out.keyframe = has_idr || (SUCCEEDED(produced->GetUINT32(MFSampleExtension_CleanPoint, &clean_point)) && clean_point);
				// Some encoders keep SPS and PPS out of band: put them back before
				// each key frame, as the MP4 writer expects.
				if (out.keyframe && !has_sps) {
					out.annex_b = r_sequence_header;
				}
				out.annex_b.insert(out.annex_b.end(), data, data + length);
				contiguous->Unlock();
				r_outputs.push_back(std::move(out));
			}
		}
		if (p_provides_samples && output.pSample) {
			output.pSample->Release();
		}
		if (p_once) {
			return true;
		}
	}
}

// Hardware encoders may ignore the GOP size: a key frame is also asked for
// explicitly, once per interval, on the frame given to the encoder.
void request_keyframe_if_due(MfEncoder::State &r_s, int64_t p_pts_usec) {
	if (r_s.last_keyframe_request_usec != INT64_MIN &&
			p_pts_usec - r_s.last_keyframe_request_usec < int64_t(r_s.config.keyframe_interval_msec) * 1000) {
		return;
	}
	r_s.last_keyframe_request_usec = p_pts_usec;
	if (r_s.codec) {
		set_codec_value(r_s.codec.Get(), CODECAPI_AVEncVideoForceKeyFrame, 1);
	}
}

} // namespace

bool MfEncoder::encode(const uint8_t *p_nv12, size_t p_row_pitch, int64_t p_pts_usec, std::vector<Output> &r_outputs,
		godot::String &r_error) {
	State &s = *state;
	if (!s.transform) {
		r_error = "encoder not open";
		return false;
	}
	if (s.base_usec == INT64_MIN) {
		s.base_usec = p_pts_usec;
	}

	// The input sample: NV12, tightly packed.
	const DWORD w = DWORD(s.config.width);
	const DWORD h = DWORD(s.config.height);
	const DWORD size = w * h * 3 / 2;
	ComPtr<IMFSample> sample;
	ComPtr<IMFMediaBuffer> buffer;
	if (FAILED(mf().CreateSample(&sample)) || FAILED(mf().CreateMemoryBuffer(size, &buffer))) {
		r_error = "cannot allocate an input sample";
		return false;
	}
	BYTE *data = nullptr;
	if (FAILED(buffer->Lock(&data, nullptr, nullptr))) {
		r_error = "cannot lock the input buffer";
		return false;
	}
	for (DWORD y = 0; y < h * 3 / 2; y++) {
		std::memcpy(data + size_t(y) * w, p_nv12 + size_t(y) * p_row_pitch, w);
	}
	buffer->Unlock();
	buffer->SetCurrentLength(size);
	sample->AddBuffer(buffer.Get());
	sample->SetSampleTime((p_pts_usec - s.base_usec) * 10);
	sample->SetSampleDuration(10000000LL / std::max(1, s.config.fps));

	if (!s.async) {
		request_keyframe_if_due(s, p_pts_usec);
		const HRESULT hr = s.transform->ProcessInput(0, sample.Get(), 0);
		if (FAILED(hr) && hr != MF_E_NOTACCEPTING) {
			r_error = hr_text("ProcessInput", hr);
			return false;
		}
		return drain(s.transform.Get(), this, s.provides_samples, s.output_buffer_size, s.base_usec, s.sequence_header, r_outputs, r_error, false);
	}

	// Asynchronous (hardware) encoder: it says when it wants input and when it
	// has output. Never wait: read the events that are already there.
	bool fed = false;
	for (int guard = 0; guard < 64; guard++) {
		ComPtr<IMFMediaEvent> event;
		const HRESULT hr = s.events->GetEvent(MF_EVENT_FLAG_NO_WAIT, &event);
		if (hr == MF_E_NO_EVENTS_AVAILABLE) {
			break;
		}
		if (FAILED(hr)) {
			r_error = hr_text("GetEvent", hr);
			return false;
		}
		MediaEventType type = MEUnknown;
		event->GetType(&type);
		if (type == METransformNeedInput) {
			s.pending_input_requests++;
		} else if (type == METransformHaveOutput) {
			if (!drain(s.transform.Get(), this, s.provides_samples, s.output_buffer_size, s.base_usec, s.sequence_header, r_outputs, r_error, true)) {
				return false;
			}
		}
		if (!fed && s.pending_input_requests > 0) {
			request_keyframe_if_due(s, p_pts_usec);
			const HRESULT in = s.transform->ProcessInput(0, sample.Get(), 0);
			if (FAILED(in)) {
				r_error = hr_text("ProcessInput", in);
				return false;
			}
			s.pending_input_requests--;
			fed = true;
		}
	}
	// If the encoder did not ask for input yet, this frame is dropped: never wait.
	return true;
}

void MfEncoder::close() {
	State &s = *state;
	if (s.transform) {
		s.transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
		s.transform->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
	}
	s.events.Reset();
	s.transform.Reset();
	s.sequence_header.clear();
	if (s.com_initialized) {
		CoUninitialize();
		s.com_initialized = false;
	}
}

} // namespace playtrail

#endif // _WIN32
