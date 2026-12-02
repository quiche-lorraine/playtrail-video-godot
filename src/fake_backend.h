#pragma once

#include <mutex>

#include "backend.h"

namespace playtrail {

// Test backend: no capture, no encoder. It behaves as if frames were encoded
// at the requested rate since start(), with a key frame every 2 s, and writes
// clips made of synthetic bytes (".fake" files) of the size a real clip would
// have at the bitrate cap. Used by the headless tests of the public API.
class FakeBackend : public Backend {
public:
	static constexpr int64_t KEYFRAME_INTERVAL_MSEC = 2000;

	godot::String file_extension() const override { return "fake"; }
	bool is_available(godot::String &r_reason) override;
	bool start(const RecorderSettings &p_settings, godot::String &r_reason) override;
	void stop() override;
	void set_paused(bool p_paused) override;
	bool write_clip(double p_seconds, const godot::Ref<godot::FileAccess> &p_file, ClipMetadata &r_meta,
			godot::String &r_reason, const std::atomic<bool> &p_abort) override;

	// Tests: simulate an asynchronous encoder failure.
	void inject_error(const godot::String &p_reason) { report_error(p_reason); }

private:
	std::mutex mutex;
	bool running = false;
	int64_t start_ticks = 0;
	int64_t stop_ticks = 0;
	RecorderSettings settings;
};

} // namespace playtrail
