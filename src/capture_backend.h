#pragma once

#include <atomic>

#include "backend.h"
#include "gpu_capture.h"

namespace playtrail {

// Capture without an encoder, for tests and measurements until the encoders
// exist (V5, V8): frames are captured and handed to a sink that only counts
// them. write_clip() always fails. Selected by an internal test hook only.
class CaptureOnlyBackend : public Backend {
public:
	godot::String file_extension() const override { return "mp4"; }
	bool is_available(godot::String &r_reason) override;
	bool start(const RecorderSettings &p_settings, godot::String &r_reason) override;
	void stop() override;
	void set_paused(bool p_paused) override { capture.set_paused(p_paused); }
	bool write_clip(double p_seconds, const godot::Ref<godot::FileAccess> &p_file, ClipMetadata &r_meta,
			godot::String &r_reason, const std::atomic<bool> &p_abort) override;

	bool needs_render_frames() const override { return true; }
	void on_render_frame() override;
	void shutdown() override;
	godot::Dictionary get_debug_stats() const override;

	void set_keep_last_frame(bool p_keep) { capture.set_keep_last_frame(p_keep); }
	bool get_last_frame(godot::PackedByteArray &r_nv12, int &r_width, int &r_height) const {
		return capture.get_last_frame(r_nv12, r_width, r_height);
	}

private:
	VulkanCapture capture;
	std::atomic<uint64_t> sink_frames{ 0 };
	std::atomic<uint64_t> sink_checksum{ 0 };
};

} // namespace playtrail
