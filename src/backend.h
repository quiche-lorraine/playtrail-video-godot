#pragma once

#include <atomic>
#include <cstdint>
#include <functional>

#include <godot_cpp/classes/file_access.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/string.hpp>

#include "settings.h"

namespace playtrail {

// What a backend tells about a clip it has written.
struct ClipMetadata {
	double duration = 0.0;
	int64_t start_ticks_msec = 0;
	int64_t end_ticks_msec = 0;
	int width = 0;
	int height = 0;
	int fps = 0;
	int64_t dropped_frames = 0;
	godot::String encoder;
};

// A capture + encoding pipeline. Every method except write_clip() is called on
// the main thread and must return at once. write_clip() runs on the writer
// thread, possibly while the main thread calls stop().
class Backend {
public:
	using ErrorCallback = std::function<void(const godot::String &)>;

	virtual ~Backend() = default;

	// File extension of the clips, without the dot.
	virtual godot::String file_extension() const = 0;
	// Cheap check: can this machine and this build record at all?
	virtual bool is_available(godot::String &r_reason) = 0;
	virtual bool start(const RecorderSettings &p_settings, godot::String &r_reason) = 0;
	virtual void stop() = 0;
	virtual void set_paused(bool p_paused) = 0;
	// Writes the last p_seconds (0 = the whole buffer) to p_file.
	virtual bool write_clip(double p_seconds, const godot::Ref<godot::FileAccess> &p_file, ClipMetadata &r_meta,
			godot::String &r_reason, const std::atomic<bool> &p_abort) = 0;

	// Segments (writer thread): writes the complete GOPs encoded since the
	// previous segment. Returns false with an empty r_reason when there is
	// nothing new yet (not an error, nothing is reported).
	virtual bool write_segment(const godot::Ref<godot::FileAccess> &p_file, ClipMetadata &r_meta, godot::String &r_reason,
			const std::atomic<bool> &p_abort) {
		r_reason = "segments are not supported by this backend";
		return false;
	}

	// Backends that capture frames get a call on the render thread after each frame.
	virtual bool needs_render_frames() const { return false; }
	virtual void on_render_frame() {}
	// Extension shutdown: stop everything, release what can be released.
	// Returns false if a thread had to be left running (the backend must then
	// stay alive until the process ends).
	virtual bool shutdown() {
		stop();
		return true;
	}
	// Performance guard (main thread): render-thread time since the last call,
	// and a way to capture less often.
	virtual bool take_render_cost(int64_t &r_sum_nsec, int64_t &r_frames) {
		r_sum_nsec = 0;
		r_frames = 0;
		return false;
	}
	virtual void reduce_capture_rate() {}
	// Tests and measurements.
	virtual godot::Dictionary get_debug_stats() const { return godot::Dictionary(); }

	// An asynchronous failure (driver, encoder) is reported through this
	// callback, from any thread. The recorder then disables itself.
	void set_error_callback(ErrorCallback p_callback) { error_callback = std::move(p_callback); }

protected:
	void report_error(const godot::String &p_reason) {
		if (error_callback) {
			error_callback(p_reason);
		}
	}

private:
	ErrorCallback error_callback;
};

// The backend of this version: there is no H.264 encoder yet (tickets V5 and V8).
class NullBackend : public Backend {
public:
	godot::String file_extension() const override { return "mp4"; }
	bool is_available(godot::String &r_reason) override {
		r_reason = "no H.264 encoder in this version of the module";
		return false;
	}
	bool start(const RecorderSettings &, godot::String &r_reason) override {
		r_reason = "no H.264 encoder in this version of the module";
		return false;
	}
	void stop() override {}
	void set_paused(bool) override {}
	bool write_clip(double, const godot::Ref<godot::FileAccess> &, ClipMetadata &, godot::String &r_reason,
			const std::atomic<bool> &) override {
		r_reason = "not recording";
		return false;
	}
};

} // namespace playtrail
