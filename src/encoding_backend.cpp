#include "encoding_backend.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/time.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/variant/packed_byte_array.hpp>

using namespace godot;

namespace playtrail {

namespace {

int64_t steady_usec() {
	return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int64_t steady_nsec() {
	return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

} // namespace

// --- RdFrameSource -----------------------------------------------------------

bool RdFrameSource::start(const RecorderSettings &p_settings, FrameSink p_sink, FailureCallback p_on_failure, String &r_reason) {
	SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
	if (tree == nullptr || tree->get_root() == nullptr) {
		r_reason = "no scene tree";
		return false;
	}
	GpuCapture::Settings settings;
	settings.height = p_settings.height;
	settings.fps = p_settings.fps;
	capture.start(settings, tree->get_root()->get_viewport_rid(), std::move(p_sink), std::move(p_on_failure));
	return true;
}

// --- GlFrameSource -----------------------------------------------------------

bool GlFrameSource::start(const RecorderSettings &p_settings, FrameSink p_sink, FailureCallback p_on_failure, String &r_reason) {
	SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
	if (tree == nullptr || tree->get_root() == nullptr) {
		r_reason = "no scene tree";
		return false;
	}
	GpuCapture::Settings settings;
	settings.height = p_settings.height;
	settings.fps = p_settings.fps;
	capture.start(settings, tree->get_root()->get_viewport_rid(), std::move(p_sink), std::move(p_on_failure));
	return true;
}

// --- AutoFrameSource ---------------------------------------------------------

FrameSource *AutoFrameSource::_pick(String &r_reason) {
	RenderingServer *rs = RenderingServer::get_singleton();
	if (rs == nullptr) {
		r_reason = "no RenderingServer";
		return nullptr;
	}
	if (rs->get_rendering_device() != nullptr) {
		return &gpu; // its own check names the driver if it is not supported
	}
	if (rs->get_current_rendering_driver_name() != "opengl3") {
		r_reason = "nothing to capture: no GPU renderer (headless or dummy driver)";
		return nullptr;
	}
	return &opengl;
}

bool AutoFrameSource::is_available(String &r_reason) {
	FrameSource *source = _pick(r_reason);
	return source != nullptr && source->is_available(r_reason);
}

bool AutoFrameSource::start(const RecorderSettings &p_settings, FrameSink p_sink, FailureCallback p_on_failure, String &r_reason) {
	active = _pick(r_reason);
	return active != nullptr && active->start(p_settings, std::move(p_sink), std::move(p_on_failure), r_reason);
}

#ifdef DEBUG_ENABLED
// --- SyntheticFrameSource ----------------------------------------------------

bool SyntheticFrameSource::start(const RecorderSettings &p_settings, FrameSink p_sink, FailureCallback, String &r_reason) {
	if (thread.joinable()) {
		thread.join(); // a previous run: its loop has already been told to quit
	}
	quit = false;
	thread = std::thread(&SyntheticFrameSource::_loop, this, p_settings, std::move(p_sink));
	r_reason = "";
	return true;
}

bool SyntheticFrameSource::shutdown() {
	quit = true;
	if (thread.joinable()) {
		thread.join(); // test source: its loop checks the flag every 2 ms
	}
	return true;
}

void SyntheticFrameSource::_loop(RecorderSettings p_settings, FrameSink p_sink) {
	const int h = p_settings.height;
	const int w = (h * 16 / 9) & ~1;
	std::vector<uint8_t> frame(size_t(w) * size_t(h) * 3 / 2);
	const int64_t period = 1000000 / std::max(1, p_settings.fps);
	int64_t next = steady_usec();
	int index = 0;
	while (!quit.load()) {
		const int64_t now = steady_usec();
		if (now < next) {
			std::this_thread::sleep_for(std::chrono::microseconds(std::min<int64_t>(next - now, 2000)));
			continue;
		}
		next += period;
		if (paused.load()) {
			continue;
		}
		// Gradient background and a square that moves one step per frame.
		const int square = std::max(8, h / 6) & ~1;
		const int sx = (index * 4) % std::max(1, w - square) & ~1;
		const int sy = (h - square) / 2 & ~1;
		for (int y = 0; y < h; y++) {
			uint8_t *row = frame.data() + size_t(y) * size_t(w);
			for (int x = 0; x < w; x++) {
				const bool in_square = x >= sx && x < sx + square && y >= sy && y < sy + square;
				row[x] = uint8_t(in_square ? 235 : 16 + (x * 200) / std::max(1, w));
			}
		}
		uint8_t *uv = frame.data() + size_t(w) * size_t(h);
		for (int y = 0; y < h / 2; y++) {
			for (int x = 0; x < w / 2; x++) {
				uv[size_t(y) * size_t(w) + size_t(x) * 2] = uint8_t(64 + (y * 128) / std::max(1, h / 2));
				uv[size_t(y) * size_t(w) + size_t(x) * 2 + 1] = uint8_t(192 - (x * 128) / std::max(1, w / 2));
			}
		}
		if (p_sink) {
			p_sink(frame.data(), size_t(w), w, h, now);
		}
		frames.fetch_add(1);
		index++;
	}
}

Dictionary SyntheticFrameSource::get_stats() const {
	Dictionary d;
	d["captures"] = int64_t(frames.load());
	return d;
}
#endif // DEBUG_ENABLED

// --- EncodingBackend ---------------------------------------------------------

EncodingBackend::EncodingBackend(std::unique_ptr<FrameSource> p_source, std::unique_ptr<Encoder> p_encoder) :
		source(std::move(p_source)), encoder(std::move(p_encoder)) {
}

bool EncodingBackend::start(const RecorderSettings &p_settings, String &r_reason) {
	settings = p_settings;
	// A GOP every 2 s: keep the window plus one GOP, and cap memory at twice
	// what the bitrate cap allows (generous for the test encoder too).
	const size_t expected = size_t(p_settings.max_bitrate_kbps) * 1000 / 8 * size_t(p_settings.buffer_seconds + 2);
	// In segment mode, the ring must also hold a whole segment and the GOP
	// being written, even if the writer is a little late.
	const int64_t window_seconds = std::max<int64_t>(p_settings.buffer_seconds, int64_t(p_settings.segment_seconds) * 2 + 4);
	ring.configure(window_seconds * 1000000, std::max<size_t>(expected * 2, 64 * 1024 * 1024));
	segment_cursor_usec = 0;
	ring.clear();
	encoder_open = false;
	encoder_failed = false;
	dropped_seen = source->dropped_count();
	ticks_offset_usec = int64_t(Time::get_singleton()->get_ticks_usec()) - steady_usec();
	return source->start(
			p_settings,
			[this](const uint8_t *p_data, size_t p_row_pitch, int p_width, int p_height, int64_t p_capture_usec) {
				_on_frame(p_data, p_row_pitch, p_width, p_height, p_capture_usec);
			},
			[this](const String &p_reason) { report_error(p_reason); }, r_reason);
}

void EncodingBackend::_on_frame(const uint8_t *p_data, size_t p_row_pitch, int p_width, int p_height, int64_t p_capture_usec) {
	if (encoder_failed) {
		return;
	}
	// Frames the source had to drop since the last one (counted here, on the
	// encoder thread, so that the render thread never takes the ring lock).
	const uint64_t dropped_now = source->dropped_count();
	if (dropped_now > dropped_seen) {
		ring.count_dropped(int64_t(dropped_now - dropped_seen));
		dropped_seen = dropped_now;
	}
	String error;
	if (!encoder_open) {
		Encoder::Config config;
		config.width = p_width;
		config.height = p_height;
		config.fps = settings.fps;
		config.max_bitrate_kbps = settings.max_bitrate_kbps;
		if (!encoder->open(config, error)) {
			encoder_failed = true;
			report_error("encoder: " + error);
			return;
		}
		width = p_width;
		height = p_height;
		encoder_open = true;
	}
	const int64_t t0 = steady_nsec();
	outputs.clear();
	if (!encoder->encode(p_data, p_row_pitch, p_capture_usec, outputs, error)) {
		encoder_failed = true;
		report_error("encoder: " + error);
		return;
	}
	encode_time.add(steady_nsec() - t0);
	for (const Encoder::Output &output : outputs) {
		if (!output.annex_b.empty()) {
			ring.push(annex_b_to_sample(output.annex_b, output.pts_usec, sets), sets);
			encoded_frames.fetch_add(1);
		}
	}
}

bool EncodingBackend::write_clip(double p_seconds, const Ref<FileAccess> &p_file, ClipMetadata &r_meta, String &r_reason,
		const std::atomic<bool> &p_abort) {
	const PacketRing::Snapshot snapshot = ring.snapshot(p_seconds);
	if (snapshot.samples.empty()) {
		r_reason = "nothing recorded yet";
		return false;
	}
	return _write_snapshot(snapshot, p_file, r_meta, r_reason, p_abort);
}

bool EncodingBackend::write_segment(const Ref<FileAccess> &p_file, ClipMetadata &r_meta, String &r_reason,
		const std::atomic<bool> &p_abort) {
	const PacketRing::Snapshot snapshot = ring.snapshot_gops_from(segment_cursor_usec.load());
	if (snapshot.samples.empty()) {
		r_reason = ""; // nothing new yet: not an error
		return false;
	}
	if (!_write_snapshot(snapshot, p_file, r_meta, r_reason, p_abort)) {
		return false;
	}
	segment_cursor_usec = snapshot.end_pts_usec; // the next segment starts on that key frame
	return true;
}

bool EncodingBackend::_write_snapshot(const PacketRing::Snapshot &snapshot, const Ref<FileAccess> &p_file, ClipMetadata &r_meta,
		String &r_reason, const std::atomic<bool> &p_abort) {
	std::vector<uint8_t> file;
	double duration = 0.0;
	if (!Mp4Writer::build(snapshot, width, height, settings.fps, file, duration)) {
		r_reason = "MP4 muxing failed";
		return false;
	}
	// Write by chunks, so that stop() and shutdown abandon the clip quickly.
	const size_t chunk = 256 * 1024;
	PackedByteArray buffer;
	for (size_t offset = 0; offset < file.size(); offset += chunk) {
		if (p_abort.load()) {
			r_reason = "stopped";
			return false;
		}
		const size_t n = std::min(chunk, file.size() - offset);
		buffer.resize(int64_t(n));
		std::memcpy(buffer.ptrw(), file.data() + offset, n);
		p_file->store_buffer(buffer);
	}
	const int64_t offset = ticks_offset_usec.load();
	r_meta.duration = duration;
	r_meta.start_ticks_msec = (snapshot.samples.front()->pts_usec + offset) / 1000;
	r_meta.end_ticks_msec = r_meta.start_ticks_msec + int64_t(std::llround(duration * 1000.0));
	r_meta.width = width;
	r_meta.height = height;
	r_meta.fps = settings.fps;
	r_meta.dropped_frames = snapshot.dropped_frames;
	r_meta.encoder = encoder->name();
	return true;
}

Dictionary EncodingBackend::get_debug_stats() const {
	Dictionary d = source->get_stats();
	d["encoder"] = encoder->name();
	d["encoded_frames"] = int64_t(encoded_frames.load());
	d["encode_mean_usec"] = encode_time.mean_usec();
	d["encode_p95_usec"] = encode_time.percentile_usec(0.95);
	d["ring_bytes"] = int64_t(ring.bytes());
	return d;
}

} // namespace playtrail
