#include "fake_backend.h"

#include <algorithm>

#include <godot_cpp/classes/time.hpp>
#include <godot_cpp/variant/packed_byte_array.hpp>

using namespace godot;

namespace playtrail {

bool FakeBackend::is_available(String &r_reason) {
	r_reason = "";
	return true;
}

bool FakeBackend::start(const RecorderSettings &p_settings, String &r_reason) {
	std::lock_guard<std::mutex> lock(mutex);
	settings = p_settings;
	start_ticks = int64_t(Time::get_singleton()->get_ticks_msec());
	stop_ticks = 0;
	running = true;
	r_reason = "";
	return true;
}

void FakeBackend::stop() {
	std::lock_guard<std::mutex> lock(mutex);
	running = false;
	stop_ticks = int64_t(Time::get_singleton()->get_ticks_msec());
}

void FakeBackend::set_paused(bool) {
}

bool FakeBackend::write_clip(double p_seconds, const Ref<FileAccess> &p_file, ClipMetadata &r_meta, String &r_reason,
		const std::atomic<bool> &p_abort) {
	int64_t begin = 0;
	int64_t end = 0;
	RecorderSettings s;
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (!running) {
			r_reason = "stopped";
			return false;
		}
		s = settings;
		end = int64_t(Time::get_singleton()->get_ticks_msec());
		const int64_t window_begin = std::max(start_ticks, end - int64_t(s.buffer_seconds) * 1000);
		const int64_t wanted = p_seconds > 0.0 ? end - int64_t(p_seconds * 1000.0) : window_begin;
		begin = std::max(window_begin, wanted);
		// A clip starts on the key frame at or before the wanted time.
		begin = start_ticks + ((begin - start_ticks) / KEYFRAME_INTERVAL_MSEC) * KEYFRAME_INTERVAL_MSEC;
	}
	if (end - begin < 1000 / std::max(1, s.fps)) {
		r_reason = "nothing recorded yet";
		return false;
	}

	const double duration = double(end - begin) / 1000.0;
	const int64_t total = int64_t(duration * s.max_bitrate_kbps * 1000.0 / 8.0);
	const String header = "PTFAKE1 duration=" + String::num(duration, 3) + " fps=" + String::num_int64(s.fps) + "\n";
	p_file->store_string(header);

	PackedByteArray chunk;
	chunk.resize(64 * 1024);
	chunk.fill(0);
	int64_t written = header.utf8().length();
	while (written < total) {
		if (p_abort.load()) {
			r_reason = "stopped";
			return false;
		}
		const int64_t n = std::min<int64_t>(chunk.size(), total - written);
		if (n < chunk.size()) {
			chunk.resize(n);
		}
		p_file->store_buffer(chunk);
		written += n;
	}

	r_meta.duration = duration;
	r_meta.start_ticks_msec = begin;
	r_meta.end_ticks_msec = end;
	r_meta.height = s.height;
	r_meta.width = (s.height * 16 / 9) & ~1;
	r_meta.fps = s.fps;
	r_meta.dropped_frames = 0;
	r_meta.encoder = "fake";
	return true;
}

} // namespace playtrail
