#ifdef __linux__

#include "vaapi_encoder.h"

#include "h264.h"

#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>

#include <va/drm/va_drm.h>
#include <va/va.h>
#include <va/va_enc_h264.h>

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>

using godot::String;

namespace playtrail {

namespace {

// --- libva, loaded at run time ------------------------------------------------

struct VaApi {
	bool loaded = false;
	decltype(&vaGetDisplayDRM) GetDisplayDRM = nullptr;
	decltype(&vaInitialize) Initialize = nullptr;
	decltype(&vaTerminate) Terminate = nullptr;
	decltype(&vaErrorStr) ErrorStr = nullptr;
	decltype(&vaQueryVendorString) QueryVendorString = nullptr;
	decltype(&vaMaxNumProfiles) MaxNumProfiles = nullptr;
	decltype(&vaMaxNumEntrypoints) MaxNumEntrypoints = nullptr;
	decltype(&vaQueryConfigProfiles) QueryConfigProfiles = nullptr;
	decltype(&vaQueryConfigEntrypoints) QueryConfigEntrypoints = nullptr;
	decltype(&vaGetConfigAttributes) GetConfigAttributes = nullptr;
	decltype(&vaCreateConfig) CreateConfig = nullptr;
	decltype(&vaDestroyConfig) DestroyConfig = nullptr;
	decltype(&vaCreateSurfaces) CreateSurfaces = nullptr;
	decltype(&vaDestroySurfaces) DestroySurfaces = nullptr;
	decltype(&vaCreateContext) CreateContext = nullptr;
	decltype(&vaDestroyContext) DestroyContext = nullptr;
	decltype(&vaCreateBuffer) CreateBuffer = nullptr;
	decltype(&vaDestroyBuffer) DestroyBuffer = nullptr;
	decltype(&vaMapBuffer) MapBuffer = nullptr;
	decltype(&vaUnmapBuffer) UnmapBuffer = nullptr;
	decltype(&vaBeginPicture) BeginPicture = nullptr;
	decltype(&vaRenderPicture) RenderPicture = nullptr;
	decltype(&vaEndPicture) EndPicture = nullptr;
	decltype(&vaSyncSurface) SyncSurface = nullptr;
	decltype(&vaQuerySurfaceStatus) QuerySurfaceStatus = nullptr;
	decltype(&vaDeriveImage) DeriveImage = nullptr;
	decltype(&vaCreateImage) CreateImage = nullptr;
	decltype(&vaDestroyImage) DestroyImage = nullptr;
	decltype(&vaPutImage) PutImage = nullptr;
	// Optional: libva's own messages, silenced (rule 1: one warning, then silence).
	decltype(&vaSetErrorCallback) SetErrorCallback = nullptr;
	decltype(&vaSetInfoCallback) SetInfoCallback = nullptr;
	// Optional (VA-API 1.9): polls a coded buffer without waiting.
	decltype(&vaSyncBuffer) SyncBuffer = nullptr;
};

bool load(VaApi &r_api) {
	// Never unloaded: driver libraries may keep threads of their own.
	void *lib = dlopen("libva.so.2", RTLD_NOW | RTLD_LOCAL);
	void *drm = lib != nullptr ? dlopen("libva-drm.so.2", RTLD_NOW | RTLD_LOCAL) : nullptr;
	if (lib == nullptr || drm == nullptr) {
		return false;
	}
#define PT_VA_LOAD(m_lib, m_name)                                                          \
	r_api.m_name = reinterpret_cast<decltype(r_api.m_name)>(dlsym(m_lib, "va" #m_name)); \
	if (r_api.m_name == nullptr) {                                                         \
		return false;                                                                      \
	}
	PT_VA_LOAD(drm, GetDisplayDRM)
	PT_VA_LOAD(lib, Initialize)
	PT_VA_LOAD(lib, Terminate)
	PT_VA_LOAD(lib, ErrorStr)
	PT_VA_LOAD(lib, QueryVendorString)
	PT_VA_LOAD(lib, MaxNumProfiles)
	PT_VA_LOAD(lib, MaxNumEntrypoints)
	PT_VA_LOAD(lib, QueryConfigProfiles)
	PT_VA_LOAD(lib, QueryConfigEntrypoints)
	PT_VA_LOAD(lib, GetConfigAttributes)
	PT_VA_LOAD(lib, CreateConfig)
	PT_VA_LOAD(lib, DestroyConfig)
	PT_VA_LOAD(lib, CreateSurfaces)
	PT_VA_LOAD(lib, DestroySurfaces)
	PT_VA_LOAD(lib, CreateContext)
	PT_VA_LOAD(lib, DestroyContext)
	PT_VA_LOAD(lib, CreateBuffer)
	PT_VA_LOAD(lib, DestroyBuffer)
	PT_VA_LOAD(lib, MapBuffer)
	PT_VA_LOAD(lib, UnmapBuffer)
	PT_VA_LOAD(lib, BeginPicture)
	PT_VA_LOAD(lib, RenderPicture)
	PT_VA_LOAD(lib, EndPicture)
	PT_VA_LOAD(lib, SyncSurface)
	PT_VA_LOAD(lib, QuerySurfaceStatus)
	PT_VA_LOAD(lib, DeriveImage)
	PT_VA_LOAD(lib, CreateImage)
	PT_VA_LOAD(lib, DestroyImage)
	PT_VA_LOAD(lib, PutImage)
#undef PT_VA_LOAD
	r_api.SetErrorCallback = reinterpret_cast<decltype(r_api.SetErrorCallback)>(dlsym(lib, "vaSetErrorCallback"));
	r_api.SetInfoCallback = reinterpret_cast<decltype(r_api.SetInfoCallback)>(dlsym(lib, "vaSetInfoCallback"));
	r_api.SyncBuffer = reinterpret_cast<decltype(r_api.SyncBuffer)>(dlsym(lib, "vaSyncBuffer"));
	return true;
}

VaApi &va() {
	static VaApi api;
	static std::once_flag once;
	std::call_once(once, [] { api.loaded = load(api); });
	return api;
}

void silent(void *, const char *) {}

String va_error(const char *p_call, VAStatus p_status) {
	return String(p_call) + " failed: " + String(va().ErrorStr(p_status));
}

// --- Device and profile ---------------------------------------------------------

struct Display {
	int fd = -1;
	VADisplay dpy = nullptr;
};

bool open_display(const char *p_path, Display &r_display) {
	r_display.fd = ::open(p_path, O_RDWR | O_CLOEXEC);
	if (r_display.fd < 0) {
		return false;
	}
	r_display.dpy = va().GetDisplayDRM(r_display.fd);
	if (r_display.dpy == nullptr) {
		::close(r_display.fd);
		r_display.fd = -1;
		return false;
	}
	if (va().SetErrorCallback != nullptr && va().SetInfoCallback != nullptr) {
		va().SetErrorCallback(r_display.dpy, silent, nullptr);
		va().SetInfoCallback(r_display.dpy, silent, nullptr);
	}
	int major = 0;
	int minor = 0;
	if (va().Initialize(r_display.dpy, &major, &minor) != VA_STATUS_SUCCESS) {
		va().Terminate(r_display.dpy);
		::close(r_display.fd);
		r_display = Display();
		return false;
	}
	return true;
}

void close_display(Display &r_display) {
	if (r_display.dpy != nullptr) {
		va().Terminate(r_display.dpy);
	}
	if (r_display.fd >= 0) {
		::close(r_display.fd);
	}
	r_display = Display();
}

struct Choice {
	std::string node;
	std::string vendor;
	VAProfile profile = VAProfileNone;
	VAEntrypoint entrypoint = VAEntrypointEncSlice;
	uint32_t rate_control = VA_RC_CBR;
	uint32_t packed_headers = 0; // sequence and picture headers written by us, if the driver takes them
	bool packed_attribute = false;
};

bool choose_profile(VADisplay p_dpy, Choice &r_choice) {
	VaApi &a = va();
	std::vector<VAProfile> profiles(size_t(std::max(1, a.MaxNumProfiles(p_dpy))));
	int profile_count = 0;
	if (a.QueryConfigProfiles(p_dpy, profiles.data(), &profile_count) != VA_STATUS_SUCCESS) {
		return false;
	}
	profiles.resize(size_t(std::max(0, profile_count)));
	// Main first (CABAC, widely supported), then High (used as Main), then
	// Constrained Baseline.
	const VAProfile wanted_profiles[] = { VAProfileH264Main, VAProfileH264High, VAProfileH264ConstrainedBaseline };
	const VAEntrypoint wanted_entrypoints[] = { VAEntrypointEncSlice, VAEntrypointEncSliceLP };
	for (VAProfile profile : wanted_profiles) {
		if (std::find(profiles.begin(), profiles.end(), profile) == profiles.end()) {
			continue;
		}
		std::vector<VAEntrypoint> entrypoints(size_t(std::max(1, a.MaxNumEntrypoints(p_dpy))));
		int entrypoint_count = 0;
		if (a.QueryConfigEntrypoints(p_dpy, profile, entrypoints.data(), &entrypoint_count) != VA_STATUS_SUCCESS) {
			continue;
		}
		entrypoints.resize(size_t(std::max(0, entrypoint_count)));
		for (VAEntrypoint entrypoint : wanted_entrypoints) {
			if (std::find(entrypoints.begin(), entrypoints.end(), entrypoint) == entrypoints.end()) {
				continue;
			}
			VAConfigAttrib attributes[3] = {};
			attributes[0].type = VAConfigAttribRTFormat;
			attributes[1].type = VAConfigAttribRateControl;
			attributes[2].type = VAConfigAttribEncPackedHeaders;
			if (a.GetConfigAttributes(p_dpy, profile, entrypoint, attributes, 3) != VA_STATUS_SUCCESS) {
				continue;
			}
			if (attributes[0].value == VA_ATTRIB_NOT_SUPPORTED || !(attributes[0].value & VA_RT_FORMAT_YUV420)) {
				continue;
			}
			if (attributes[1].value == VA_ATTRIB_NOT_SUPPORTED) {
				continue;
			}
			if (attributes[1].value & VA_RC_CBR) {
				r_choice.rate_control = VA_RC_CBR;
			} else if (attributes[1].value & VA_RC_VBR) {
				r_choice.rate_control = VA_RC_VBR;
			} else {
				continue;
			}
			r_choice.packed_attribute = attributes[2].value != VA_ATTRIB_NOT_SUPPORTED;
			r_choice.packed_headers = r_choice.packed_attribute
					? attributes[2].value & (VA_ENC_PACKED_HEADER_SEQUENCE | VA_ENC_PACKED_HEADER_PICTURE)
					: 0;
			r_choice.profile = profile;
			r_choice.entrypoint = entrypoint;
			return true;
		}
	}
	return false;
}

// Every render node, in order, until one encodes H.264. With p_keep, the
// display stays open for the caller.
bool probe(Choice &r_choice, Display *r_keep, String &r_reason) {
	if (!va().loaded) {
		r_reason = "VA-API (libva) is not installed";
		return false;
	}
	bool any_node = false;
	for (int i = 128; i < 192; i++) {
		char path[32];
		snprintf(path, sizeof(path), "/dev/dri/renderD%d", i);
		if (access(path, F_OK) != 0) {
			continue;
		}
		any_node = true;
		Display display;
		if (!open_display(path, display)) {
			continue;
		}
		Choice choice;
		if (choose_profile(display.dpy, choice)) {
			choice.node = path;
			const char *vendor = va().QueryVendorString(display.dpy);
			choice.vendor = vendor != nullptr ? vendor : "";
			r_choice = choice;
			if (r_keep != nullptr) {
				*r_keep = display;
			} else {
				close_display(display);
			}
			r_reason = "";
			return true;
		}
		close_display(display);
	}
	r_reason = any_node ? "no H.264 encoder in VA-API on this GPU" : "no GPU render node for VA-API";
	return false;
}

// --- H.264 headers ---------------------------------------------------------------

const int LOG2_MAX_FRAME_NUM = 8;
const int MAX_GOP_FRAMES = 255; // frame_num never wraps inside a GOP
const int INIT_QP = 26;

int level_for(int p_mbs, int p_fps, int p_kbps) {
	struct Level {
		int idc;
		int max_frame_mbs;
		int max_mbs_per_sec;
		int max_kbps;
	};
	static const Level levels[] = {
		{ 31, 3600, 108000, 14000 },
		{ 32, 5120, 216000, 20000 },
		{ 40, 8192, 245760, 20000 },
		{ 42, 8704, 522240, 50000 },
		{ 50, 22080, 589824, 135000 },
		{ 51, 36864, 983040, 240000 },
	};
	for (const Level &l : levels) {
		if (p_mbs <= l.max_frame_mbs && int64_t(p_mbs) * p_fps <= l.max_mbs_per_sec && p_kbps <= l.max_kbps) {
			return l.idc;
		}
	}
	return 52;
}

} // namespace

// --- Encoder ---------------------------------------------------------------------

struct VaapiEncoder::State {
	static constexpr int SLOTS = 6;
	static constexpr int MAX_IN_FLIGHT = 4; // < SLOTS: a slot and its reference are done before reuse

	struct Pending {
		int slot = 0;
		int64_t pts_usec = 0;
		bool keyframe = false;
	};

	Config config;
	Choice choice;
	Display display;
	VAConfigID va_config = VA_INVALID_ID;
	VAContextID context = VA_INVALID_ID;
	VASurfaceID input[SLOTS] = {};
	VASurfaceID recon[SLOTS] = {};
	VABufferID coded[SLOTS] = {};
	bool surfaces_created = false;
	bool upload_derive_failed = false;
	bool sync_buffer_unsupported = false;
	VAImage upload_image = {};
	bool upload_image_valid = false;
	std::deque<Pending> pending;
	int next_slot = 0;

	int mb_width = 0;
	int mb_height = 0;
	int level_idc = 31;
	int profile_idc = 77;
	bool cabac = true;
	int64_t last_keyframe_usec = INT64_MIN;
	uint32_t frame_in_gop = 0;
	uint32_t idr_pic_id = 0;
	int ref_slot = -1;
	uint32_t ref_frame_in_gop = 0;
	std::vector<uint8_t> sps_nal; // with start code
	std::vector<uint8_t> pps_nal;
	std::vector<VABufferID> frame_buffers;
};

VaapiEncoder::VaapiEncoder() :
		state(std::make_unique<State>()) {}

VaapiEncoder::~VaapiEncoder() {
	close();
}

bool VaapiEncoder::is_available(String &r_reason) {
	// Main thread: opens each render node once and loads the VA driver, then
	// keeps the answer for the session.
	// (A plain std::string: a static Godot String would be destroyed after
	// the engine.)
	static std::mutex mutex;
	static bool probed = false;
	static bool available = false;
	static std::string reason;
	std::lock_guard<std::mutex> lock(mutex);
	if (!probed) {
		Choice choice;
		String why;
		available = probe(choice, nullptr, why);
		reason = why.utf8().get_data();
		probed = true;
	}
	r_reason = String::utf8(reason.c_str());
	return available;
}

namespace {

void write_parameter_sets(const VaapiEncoder::State &p_s, std::vector<uint8_t> &r_sps, std::vector<uint8_t> &r_pps) {
	BitWriter sps;
	sps.bits(uint32_t(p_s.profile_idc), 8);
	sps.bits(p_s.profile_idc == 66 ? 0xC0 : 0x00, 8); // Constrained Baseline: constraint_set0 and set1
	sps.bits(uint32_t(p_s.level_idc), 8);
	sps.ue(0); // seq_parameter_set_id
	if (p_s.profile_idc == 100) {
		sps.ue(1); // chroma_format_idc: 4:2:0
		sps.ue(0); // bit_depth_luma_minus8
		sps.ue(0); // bit_depth_chroma_minus8
		sps.bit(false); // qpprime_y_zero_transform_bypass_flag
		sps.bit(false); // seq_scaling_matrix_present_flag
	}
	sps.ue(LOG2_MAX_FRAME_NUM - 4);
	sps.ue(2); // pic_order_cnt_type: no B frames
	sps.ue(1); // max_num_ref_frames
	sps.bit(false); // gaps_in_frame_num_value_allowed_flag
	sps.ue(uint32_t(p_s.mb_width - 1));
	sps.ue(uint32_t(p_s.mb_height - 1));
	sps.bit(true); // frame_mbs_only_flag
	sps.bit(true); // direct_8x8_inference_flag
	const int crop_right = (p_s.mb_width * 16 - p_s.config.width) / 2;
	const int crop_bottom = (p_s.mb_height * 16 - p_s.config.height) / 2;
	const bool crop = crop_right != 0 || crop_bottom != 0;
	sps.bit(crop);
	if (crop) {
		sps.ue(0);
		sps.ue(uint32_t(crop_right));
		sps.ue(0);
		sps.ue(uint32_t(crop_bottom));
	}
	sps.bit(true); // vui_parameters_present_flag
	sps.bit(false); // aspect_ratio_info_present_flag
	sps.bit(false); // overscan_info_present_flag
	sps.bit(true); // video_signal_type_present_flag
	sps.bits(5, 3); // video_format: unspecified
	sps.bit(false); // video_full_range_flag: limited range
	sps.bit(true); // colour_description_present_flag
	sps.bits(1, 8); // colour_primaries: BT.709
	sps.bits(1, 8); // transfer_characteristics: BT.709
	sps.bits(1, 8); // matrix_coefficients: BT.709
	sps.bit(false); // chroma_loc_info_present_flag
	sps.bit(true); // timing_info_present_flag
	sps.bits(1, 32); // num_units_in_tick
	sps.bits(uint32_t(p_s.config.fps * 2), 32); // time_scale
	sps.bit(false); // fixed_frame_rate_flag
	sps.bit(false); // nal_hrd_parameters_present_flag
	sps.bit(false); // vcl_hrd_parameters_present_flag
	sps.bit(false); // pic_struct_present_flag
	sps.bit(true); // bitstream_restriction_flag
	sps.bit(true); // motion_vectors_over_pic_boundaries_flag
	sps.ue(2); // max_bytes_per_pic_denom
	sps.ue(1); // max_bits_per_mb_denom
	sps.ue(15); // log2_max_mv_length_horizontal
	sps.ue(15); // log2_max_mv_length_vertical
	sps.ue(0); // max_num_reorder_frames
	sps.ue(1); // max_dec_frame_buffering
	sps.trailing();
	r_sps.clear();
	append_nal(r_sps, 3, 7, sps.data());

	BitWriter pps;
	pps.ue(0); // pic_parameter_set_id
	pps.ue(0); // seq_parameter_set_id
	pps.bit(p_s.cabac); // entropy_coding_mode_flag
	pps.bit(false); // bottom_field_pic_order_in_frame_present_flag
	pps.ue(0); // num_slice_groups_minus1
	pps.ue(0); // num_ref_idx_l0_default_active_minus1
	pps.ue(0); // num_ref_idx_l1_default_active_minus1
	pps.bit(false); // weighted_pred_flag
	pps.bits(0, 2); // weighted_bipred_idc
	pps.se(INIT_QP - 26); // pic_init_qp_minus26
	pps.se(0); // pic_init_qs_minus26
	pps.se(0); // chroma_qp_index_offset
	pps.bit(true); // deblocking_filter_control_present_flag
	pps.bit(false); // constrained_intra_pred_flag
	pps.bit(false); // redundant_pic_cnt_present_flag
	pps.trailing();
	r_pps.clear();
	append_nal(r_pps, 3, 8, pps.data());
}

void invalid_picture(VAPictureH264 &r_picture) {
	r_picture = VAPictureH264();
	r_picture.picture_id = VA_INVALID_SURFACE;
	r_picture.flags = VA_PICTURE_H264_INVALID;
}

void copy_nv12(uint8_t *p_dst, const VAImage &p_image, const uint8_t *p_src, size_t p_pitch, int p_width, int p_height) {
	for (int y = 0; y < p_height; y++) {
		std::memcpy(p_dst + p_image.offsets[0] + size_t(y) * p_image.pitches[0], p_src + size_t(y) * p_pitch, size_t(p_width));
	}
	const uint8_t *uv = p_src + size_t(p_height) * p_pitch;
	for (int y = 0; y < p_height / 2; y++) {
		std::memcpy(p_dst + p_image.offsets[1] + size_t(y) * p_image.pitches[1], uv + size_t(y) * p_pitch, size_t(p_width));
	}
}

} // namespace

bool VaapiEncoder::open(const Config &p_config, String &r_error) {
	close();
	State &s = *state;
	VaApi &a = va();
	if (p_config.width < 16 || p_config.height < 16 || (p_config.width & 1) || (p_config.height & 1)) {
		r_error = "invalid size";
		return false;
	}
	s.config = p_config;
	s.config.fps = std::max(1, p_config.fps);
	// On the encoder thread: its own display, separate from the probe's.
	if (!probe(s.choice, &s.display, r_error)) {
		return false;
	}
	s.mb_width = (s.config.width + 15) / 16;
	s.mb_height = (s.config.height + 15) / 16;
	s.level_idc = level_for(s.mb_width * s.mb_height, s.config.fps, s.config.max_bitrate_kbps);
	s.profile_idc = s.choice.profile == VAProfileH264ConstrainedBaseline ? 66 : (s.choice.profile == VAProfileH264High ? 100 : 77);
	s.cabac = s.profile_idc != 66;
	write_parameter_sets(s, s.sps_nal, s.pps_nal);

	VAConfigAttrib attributes[3] = {};
	int attribute_count = 2;
	attributes[0].type = VAConfigAttribRTFormat;
	attributes[0].value = VA_RT_FORMAT_YUV420;
	attributes[1].type = VAConfigAttribRateControl;
	attributes[1].value = s.choice.rate_control;
	if (s.choice.packed_attribute) {
		attributes[2].type = VAConfigAttribEncPackedHeaders;
		attributes[2].value = s.choice.packed_headers;
		attribute_count = 3;
	}
	VAStatus status = a.CreateConfig(s.display.dpy, s.choice.profile, s.choice.entrypoint, attributes, attribute_count, &s.va_config);
	if (status != VA_STATUS_SUCCESS) {
		r_error = va_error("vaCreateConfig", status);
		close();
		return false;
	}
	const unsigned surface_width = unsigned(s.mb_width * 16);
	const unsigned surface_height = unsigned(s.mb_height * 16);
	status = a.CreateSurfaces(s.display.dpy, VA_RT_FORMAT_YUV420, surface_width, surface_height, s.input, State::SLOTS, nullptr, 0);
	if (status == VA_STATUS_SUCCESS) {
		status = a.CreateSurfaces(s.display.dpy, VA_RT_FORMAT_YUV420, surface_width, surface_height, s.recon, State::SLOTS, nullptr, 0);
		if (status != VA_STATUS_SUCCESS) {
			a.DestroySurfaces(s.display.dpy, s.input, State::SLOTS);
		}
	}
	if (status != VA_STATUS_SUCCESS) {
		r_error = va_error("vaCreateSurfaces", status);
		close();
		return false;
	}
	s.surfaces_created = true;
	std::vector<VASurfaceID> targets(s.input, s.input + State::SLOTS);
	targets.insert(targets.end(), s.recon, s.recon + State::SLOTS);
	status = a.CreateContext(s.display.dpy, s.va_config, int(surface_width), int(surface_height), VA_PROGRESSIVE, targets.data(),
			int(targets.size()), &s.context);
	if (status != VA_STATUS_SUCCESS) {
		r_error = va_error("vaCreateContext", status);
		close();
		return false;
	}
	// Room for the worst case: an uncompressed picture.
	const unsigned coded_size = surface_width * surface_height * 3 / 2 + 65536;
	for (int i = 0; i < State::SLOTS; i++) {
		s.coded[i] = VA_INVALID_ID;
	}
	for (int i = 0; i < State::SLOTS; i++) {
		status = a.CreateBuffer(s.display.dpy, s.context, VAEncCodedBufferType, coded_size, 1, nullptr, &s.coded[i]);
		if (status != VA_STATUS_SUCCESS) {
			r_error = va_error("vaCreateBuffer (coded)", status);
			close();
			return false;
		}
	}
	s.last_keyframe_usec = INT64_MIN;
	s.frame_in_gop = 0;
	s.idr_pic_id = 0;
	s.ref_slot = -1;
	s.next_slot = 0;
	s.pending.clear();
	return true;
}

namespace {

bool upload(VaapiEncoder::State &r_s, int p_slot, const uint8_t *p_nv12, size_t p_pitch, String &r_error) {
	VaApi &a = va();
	const int w = r_s.config.width;
	const int h = r_s.config.height;
	if (!r_s.upload_derive_failed) {
		// Straight into the surface, when the driver lets the CPU map it.
		VAImage image = {};
		if (a.DeriveImage(r_s.display.dpy, r_s.input[p_slot], &image) == VA_STATUS_SUCCESS) {
			bool ok = false;
			void *mapped = nullptr;
			if (image.format.fourcc == VA_FOURCC_NV12 && a.MapBuffer(r_s.display.dpy, image.buf, &mapped) == VA_STATUS_SUCCESS) {
				copy_nv12(static_cast<uint8_t *>(mapped), image, p_nv12, p_pitch, w, h);
				a.UnmapBuffer(r_s.display.dpy, image.buf);
				ok = true;
			}
			a.DestroyImage(r_s.display.dpy, image.image_id);
			if (ok) {
				return true;
			}
		}
		r_s.upload_derive_failed = true;
	}
	// Otherwise through an image of our own, copied by the driver.
	if (!r_s.upload_image_valid) {
		VAImageFormat format = {};
		format.fourcc = VA_FOURCC_NV12;
		format.byte_order = VA_LSB_FIRST;
		format.bits_per_pixel = 12;
		const VAStatus status = a.CreateImage(r_s.display.dpy, &format, w, h, &r_s.upload_image);
		if (status != VA_STATUS_SUCCESS) {
			r_error = va_error("vaCreateImage", status);
			return false;
		}
		r_s.upload_image_valid = true;
	}
	void *mapped = nullptr;
	VAStatus status = a.MapBuffer(r_s.display.dpy, r_s.upload_image.buf, &mapped);
	if (status != VA_STATUS_SUCCESS) {
		r_error = va_error("vaMapBuffer (image)", status);
		return false;
	}
	copy_nv12(static_cast<uint8_t *>(mapped), r_s.upload_image, p_nv12, p_pitch, w, h);
	a.UnmapBuffer(r_s.display.dpy, r_s.upload_image.buf);
	status = a.PutImage(r_s.display.dpy, r_s.input[p_slot], r_s.upload_image.image_id, 0, 0, unsigned(w), unsigned(h), 0, 0,
			unsigned(w), unsigned(h));
	if (status != VA_STATUS_SUCCESS) {
		r_error = va_error("vaPutImage", status);
		return false;
	}
	return true;
}

bool add_buffer(VaapiEncoder::State &r_s, VABufferType p_type, size_t p_size, const void *p_data, String &r_error) {
	VABufferID id = VA_INVALID_ID;
	const VAStatus status = va().CreateBuffer(r_s.display.dpy, r_s.context, p_type, unsigned(p_size), 1, const_cast<void *>(p_data), &id);
	if (status != VA_STATUS_SUCCESS) {
		r_error = va_error("vaCreateBuffer", status);
		return false;
	}
	r_s.frame_buffers.push_back(id);
	return true;
}

template <typename T>
bool add_misc(VaapiEncoder::State &r_s, VAEncMiscParameterType p_type, const T &p_value, String &r_error) {
	std::vector<uint8_t> raw(sizeof(VAEncMiscParameterBuffer) + sizeof(T));
	VAEncMiscParameterBuffer *misc = reinterpret_cast<VAEncMiscParameterBuffer *>(raw.data());
	misc->type = p_type;
	std::memcpy(misc->data, &p_value, sizeof(T));
	return add_buffer(r_s, VAEncMiscParameterBufferType, raw.size(), raw.data(), r_error);
}

bool add_packed_header(VaapiEncoder::State &r_s, uint32_t p_type, const std::vector<uint8_t> &p_nal, String &r_error) {
	VAEncPackedHeaderParameterBuffer parameters = {};
	parameters.type = p_type;
	parameters.bit_length = uint32_t(p_nal.size() * 8);
	parameters.has_emulation_bytes = 1; // append_nal() already wrote them
	return add_buffer(r_s, VAEncPackedHeaderParameterBufferType, sizeof(parameters), &parameters, r_error) &&
			add_buffer(r_s, VAEncPackedHeaderDataBufferType, p_nal.size(), p_nal.data(), r_error);
}

bool submit(VaapiEncoder::State &r_s, int p_slot, bool p_keyframe, String &r_error) {
	VaApi &a = va();
	const uint32_t bits_per_second = uint32_t(r_s.config.max_bitrate_kbps) * 1000u;
	const uint32_t gop_frames = uint32_t(std::clamp(r_s.config.fps * r_s.config.keyframe_interval_msec / 1000, 1, MAX_GOP_FRAMES));
	bool ok = true;
	if (p_keyframe) {
		VAEncSequenceParameterBufferH264 seq = {};
		seq.seq_parameter_set_id = 0;
		seq.level_idc = uint8_t(r_s.level_idc);
		seq.intra_period = gop_frames;
		seq.intra_idr_period = gop_frames;
		seq.ip_period = 1;
		seq.bits_per_second = bits_per_second;
		seq.max_num_ref_frames = 1;
		seq.picture_width_in_mbs = uint16_t(r_s.mb_width);
		seq.picture_height_in_mbs = uint16_t(r_s.mb_height);
		seq.seq_fields.bits.chroma_format_idc = 1;
		seq.seq_fields.bits.frame_mbs_only_flag = 1;
		seq.seq_fields.bits.direct_8x8_inference_flag = 1;
		seq.seq_fields.bits.log2_max_frame_num_minus4 = LOG2_MAX_FRAME_NUM - 4;
		seq.seq_fields.bits.pic_order_cnt_type = 2;
		const int crop_right = (r_s.mb_width * 16 - r_s.config.width) / 2;
		const int crop_bottom = (r_s.mb_height * 16 - r_s.config.height) / 2;
		seq.frame_cropping_flag = crop_right != 0 || crop_bottom != 0;
		seq.frame_crop_right_offset = uint32_t(crop_right);
		seq.frame_crop_bottom_offset = uint32_t(crop_bottom);
		seq.vui_parameters_present_flag = 1;
		seq.vui_fields.bits.timing_info_present_flag = 1;
		seq.vui_fields.bits.bitstream_restriction_flag = 1;
		seq.vui_fields.bits.motion_vectors_over_pic_boundaries_flag = 1;
		seq.vui_fields.bits.log2_max_mv_length_horizontal = 15;
		seq.vui_fields.bits.log2_max_mv_length_vertical = 15;
		seq.num_units_in_tick = 1;
		seq.time_scale = uint32_t(r_s.config.fps * 2);
		ok = ok && add_buffer(r_s, VAEncSequenceParameterBufferType, sizeof(seq), &seq, r_error);

		VAEncMiscParameterRateControl rate = {};
		rate.bits_per_second = bits_per_second;
		rate.target_percentage = r_s.choice.rate_control == VA_RC_CBR ? 100 : 90;
		rate.window_size = 1000;
		ok = ok && add_misc(r_s, VAEncMiscParameterTypeRateControl, rate, r_error);
		VAEncMiscParameterFrameRate frame_rate = {};
		frame_rate.framerate = uint32_t(r_s.config.fps) | (1u << 16);
		ok = ok && add_misc(r_s, VAEncMiscParameterTypeFrameRate, frame_rate, r_error);
		VAEncMiscParameterHRD hrd = {};
		hrd.buffer_size = bits_per_second; // one second
		hrd.initial_buffer_fullness = bits_per_second / 4 * 3;
		ok = ok && add_misc(r_s, VAEncMiscParameterTypeHRD, hrd, r_error);

		if (r_s.choice.packed_headers & VA_ENC_PACKED_HEADER_SEQUENCE) {
			ok = ok && add_packed_header(r_s, VAEncPackedHeaderSequence, r_s.sps_nal, r_error);
		}
		if (r_s.choice.packed_headers & VA_ENC_PACKED_HEADER_PICTURE) {
			ok = ok && add_packed_header(r_s, VAEncPackedHeaderPicture, r_s.pps_nal, r_error);
		}
	}

	// POC type 2: the order count follows frame_num (2 per frame).
	const uint32_t frame_num = r_s.frame_in_gop % (1u << LOG2_MAX_FRAME_NUM);
	VAEncPictureParameterBufferH264 pic = {};
	pic.CurrPic.picture_id = r_s.recon[p_slot];
	pic.CurrPic.frame_idx = frame_num;
	pic.CurrPic.flags = 0;
	pic.CurrPic.TopFieldOrderCnt = int32_t(2 * r_s.frame_in_gop);
	pic.CurrPic.BottomFieldOrderCnt = pic.CurrPic.TopFieldOrderCnt;
	for (VAPictureH264 &ref : pic.ReferenceFrames) {
		invalid_picture(ref);
	}
	VAPictureH264 reference;
	invalid_picture(reference);
	if (!p_keyframe && r_s.ref_slot >= 0) {
		reference.picture_id = r_s.recon[r_s.ref_slot];
		reference.frame_idx = r_s.ref_frame_in_gop % (1u << LOG2_MAX_FRAME_NUM);
		reference.flags = VA_PICTURE_H264_SHORT_TERM_REFERENCE;
		reference.TopFieldOrderCnt = int32_t(2 * r_s.ref_frame_in_gop);
		reference.BottomFieldOrderCnt = reference.TopFieldOrderCnt;
		pic.ReferenceFrames[0] = reference;
	}
	pic.coded_buf = r_s.coded[p_slot];
	pic.pic_parameter_set_id = 0;
	pic.seq_parameter_set_id = 0;
	pic.last_picture = 0;
	pic.frame_num = uint16_t(frame_num);
	pic.pic_init_qp = INIT_QP;
	pic.num_ref_idx_l0_active_minus1 = 0;
	pic.num_ref_idx_l1_active_minus1 = 0;
	pic.pic_fields.bits.idr_pic_flag = p_keyframe;
	pic.pic_fields.bits.reference_pic_flag = 1;
	pic.pic_fields.bits.entropy_coding_mode_flag = r_s.cabac;
	pic.pic_fields.bits.deblocking_filter_control_present_flag = 1;
	ok = ok && add_buffer(r_s, VAEncPictureParameterBufferType, sizeof(pic), &pic, r_error);

	VAEncSliceParameterBufferH264 slice = {};
	slice.macroblock_address = 0;
	slice.num_macroblocks = uint32_t(r_s.mb_width * r_s.mb_height);
	slice.macroblock_info = VA_INVALID_ID;
	slice.slice_type = p_keyframe ? 2 : 0; // I or P
	slice.pic_parameter_set_id = 0;
	slice.idr_pic_id = uint16_t(r_s.idr_pic_id);
	slice.num_ref_idx_active_override_flag = 0;
	for (VAPictureH264 &ref : slice.RefPicList0) {
		invalid_picture(ref);
	}
	for (VAPictureH264 &ref : slice.RefPicList1) {
		invalid_picture(ref);
	}
	if (!p_keyframe) {
		slice.RefPicList0[0] = reference;
	}
	ok = ok && add_buffer(r_s, VAEncSliceParameterBufferType, sizeof(slice), &slice, r_error);

	if (ok) {
		VAStatus status = a.BeginPicture(r_s.display.dpy, r_s.context, r_s.input[p_slot]);
		if (status == VA_STATUS_SUCCESS) {
			status = a.RenderPicture(r_s.display.dpy, r_s.context, r_s.frame_buffers.data(), int(r_s.frame_buffers.size()));
			const VAStatus end = a.EndPicture(r_s.display.dpy, r_s.context); // always, after a begin
			if (status == VA_STATUS_SUCCESS) {
				status = end;
			}
		}
		if (status != VA_STATUS_SUCCESS) {
			r_error = va_error("encoding a picture", status);
			ok = false;
		}
	}
	for (VABufferID id : r_s.frame_buffers) {
		a.DestroyBuffer(r_s.display.dpy, id);
	}
	r_s.frame_buffers.clear();
	return ok;
}

// The oldest picture in flight, if the GPU is done with it (or once it is, with p_wait).
bool collect(VaapiEncoder::State &r_s, bool p_wait, std::vector<Encoder::Output> &r_outputs, bool &r_collected, String &r_error) {
	VaApi &a = va();
	r_collected = false;
	if (r_s.pending.empty()) {
		return true;
	}
	const VaapiEncoder::State::Pending pending = r_s.pending.front();
	VAStatus status = VA_STATUS_SUCCESS;
	bool synced = false;
	if (a.SyncBuffer != nullptr && !r_s.sync_buffer_unsupported) {
		status = a.SyncBuffer(r_s.display.dpy, r_s.coded[pending.slot], p_wait ? VA_TIMEOUT_INFINITE : 0);
		if (status == VA_STATUS_ERROR_TIMEDOUT && !p_wait) {
			return true; // not yet: next frame
		}
		if (status == VA_STATUS_ERROR_UNIMPLEMENTED) {
			r_s.sync_buffer_unsupported = true; // older driver: surface status below
		} else if (status != VA_STATUS_SUCCESS) {
			r_error = va_error("vaSyncBuffer", status);
			return false;
		} else {
			synced = true;
		}
	}
	if (!synced) {
		if (!p_wait) {
			VASurfaceStatus surface_status = VASurfaceRendering;
			status = a.QuerySurfaceStatus(r_s.display.dpy, r_s.input[pending.slot], &surface_status);
			if (status != VA_STATUS_SUCCESS) {
				r_error = va_error("vaQuerySurfaceStatus", status);
				return false;
			}
			if (surface_status & VASurfaceRendering) {
				return true; // not yet: next frame
			}
		}
		status = a.SyncSurface(r_s.display.dpy, r_s.input[pending.slot]);
		if (status != VA_STATUS_SUCCESS) {
			r_error = va_error("vaSyncSurface", status);
			return false;
		}
	}
	VACodedBufferSegment *segment = nullptr;
	status = a.MapBuffer(r_s.display.dpy, r_s.coded[pending.slot], reinterpret_cast<void **>(&segment));
	if (status != VA_STATUS_SUCCESS) {
		r_error = va_error("vaMapBuffer (coded)", status);
		return false;
	}
	r_outputs.emplace_back();
	Encoder::Output &output = r_outputs.back();
	output.pts_usec = pending.pts_usec;
	output.keyframe = pending.keyframe;
	bool overflow = false;
	for (; segment != nullptr; segment = static_cast<VACodedBufferSegment *>(segment->next)) {
		if (segment->status & VA_CODED_BUF_STATUS_SLICE_OVERFLOW_MASK) {
			overflow = true;
		}
		const uint8_t *data = static_cast<const uint8_t *>(segment->buf);
		output.annex_b.insert(output.annex_b.end(), data, data + segment->size);
	}
	a.UnmapBuffer(r_s.display.dpy, r_s.coded[pending.slot]);
	r_s.pending.pop_front();
	r_collected = true;
	if (overflow) {
		r_error = "coded picture larger than its buffer";
		return false;
	}
	if (pending.keyframe) {
		// A driver that takes no packed headers writes its own; if it wrote
		// none, ours go first (same parameters).
		bool has_sps = false;
		for (const NalView &nal : split_annex_b(output.annex_b.data(), output.annex_b.size())) {
			has_sps = has_sps || nal.type() == 7;
		}
		if (!has_sps) {
			std::vector<uint8_t> headers = r_s.sps_nal;
			headers.insert(headers.end(), r_s.pps_nal.begin(), r_s.pps_nal.end());
			output.annex_b.insert(output.annex_b.begin(), headers.begin(), headers.end());
		}
	}
	return true;
}

} // namespace

bool VaapiEncoder::encode(const uint8_t *p_nv12, size_t p_row_pitch, int64_t p_pts_usec, std::vector<Output> &r_outputs,
		String &r_error) {
	State &s = *state;
	if (s.context == VA_INVALID_ID) {
		r_error = "encoder not open";
		return false;
	}
	bool collected = true;
	while (collected) {
		if (!collect(s, false, r_outputs, collected, r_error)) {
			return false;
		}
	}
	// Too many pictures in flight: wait for the oldest (encoder thread only).
	if (int(s.pending.size()) >= State::MAX_IN_FLIGHT && !collect(s, true, r_outputs, collected, r_error)) {
		return false;
	}

	const int slot = s.next_slot;
	s.next_slot = (s.next_slot + 1) % State::SLOTS;
	if (!upload(s, slot, p_nv12, p_row_pitch, r_error)) {
		return false;
	}
	const bool keyframe = s.last_keyframe_usec == INT64_MIN ||
			p_pts_usec - s.last_keyframe_usec >= int64_t(s.config.keyframe_interval_msec) * 1000 ||
			s.frame_in_gop + 1 >= uint32_t(MAX_GOP_FRAMES);
	if (keyframe) {
		if (s.last_keyframe_usec != INT64_MIN) {
			s.idr_pic_id = (s.idr_pic_id + 1) % 65536;
		}
		s.last_keyframe_usec = p_pts_usec;
		s.frame_in_gop = 0;
		s.ref_slot = -1;
	}
	if (!submit(s, slot, keyframe, r_error)) {
		return false;
	}
	s.pending.push_back({ slot, p_pts_usec, keyframe });
	s.ref_slot = slot;
	s.ref_frame_in_gop = s.frame_in_gop;
	s.frame_in_gop++;

	// A synchronous driver is already done.
	collected = true;
	while (collected) {
		if (!collect(s, false, r_outputs, collected, r_error)) {
			return false;
		}
	}
	return true;
}

void VaapiEncoder::close() {
	State &s = *state;
	if (s.display.dpy == nullptr) {
		return;
	}
	VaApi &a = va();
	// Pictures still in flight are abandoned: the driver finishes or drops them.
	s.pending.clear();
	for (int i = 0; i < State::SLOTS; i++) {
		if (s.coded[i] != VA_INVALID_ID && s.context != VA_INVALID_ID) {
			a.DestroyBuffer(s.display.dpy, s.coded[i]);
		}
		s.coded[i] = VA_INVALID_ID;
	}
	if (s.upload_image_valid) {
		a.DestroyImage(s.display.dpy, s.upload_image.image_id);
		s.upload_image_valid = false;
	}
	s.upload_derive_failed = false;
	s.sync_buffer_unsupported = false;
	if (s.context != VA_INVALID_ID) {
		a.DestroyContext(s.display.dpy, s.context);
		s.context = VA_INVALID_ID;
	}
	if (s.surfaces_created) {
		a.DestroySurfaces(s.display.dpy, s.input, State::SLOTS);
		a.DestroySurfaces(s.display.dpy, s.recon, State::SLOTS);
		s.surfaces_created = false;
	}
	if (s.va_config != VA_INVALID_ID) {
		a.DestroyConfig(s.display.dpy, s.va_config);
		s.va_config = VA_INVALID_ID;
	}
	close_display(s.display);
}

} // namespace playtrail

#endif // __linux__
