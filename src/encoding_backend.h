#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>

#include "backend.h"
#include "encoder.h"
#include "gl_capture.h"
#include "gpu_capture.h"
#include "packet_ring.h"

namespace playtrail {

// Where frames come from. The sink is called on the source's own thread.
class FrameSource {
public:
	using FailureCallback = GpuCapture::FailureCallback;
	using FrameSink = GpuCapture::FrameSink;

	virtual ~FrameSource() = default;
	virtual bool is_available(godot::String &r_reason) = 0;
	virtual bool start(const RecorderSettings &p_settings, FrameSink p_sink, FailureCallback p_on_failure, godot::String &r_reason) = 0;
	virtual void stop() = 0;
	virtual void set_paused(bool p_paused) = 0;
	virtual bool needs_render_frames() const { return false; }
	virtual void on_render_frame() {}
	virtual bool shutdown() {
		stop();
		return true;
	}
	virtual godot::Dictionary get_stats() const { return godot::Dictionary(); }
	virtual bool take_cost(int64_t &r_sum_nsec, int64_t &r_frames) {
		r_sum_nsec = 0;
		r_frames = 0;
		return false;
	}
	virtual void halve_rate() {}
	// Any thread: frames lost so far by the source.
	virtual uint64_t dropped_count() const { return 0; }
};

// The game's main viewport, captured on the GPU through the RenderingDevice
// (Vulkan or Direct3D 12).
class RdFrameSource : public FrameSource {
public:
	bool is_available(godot::String &r_reason) override { return GpuCapture::check_supported(r_reason); }
	bool start(const RecorderSettings &p_settings, FrameSink p_sink, FailureCallback p_on_failure, godot::String &r_reason) override;
	void stop() override { capture.stop(); }
	void set_paused(bool p_paused) override { capture.set_paused(p_paused); }
	bool needs_render_frames() const override { return true; }
	void on_render_frame() override { capture.on_render_frame(); }
	bool shutdown() override { return capture.shutdown(); }
	godot::Dictionary get_stats() const override { return capture.get_stats(); }
	bool take_cost(int64_t &r_sum_nsec, int64_t &r_frames) override {
		capture.take_cost(r_sum_nsec, r_frames);
		return true;
	}
	void halve_rate() override { capture.halve_rate(); }
	uint64_t dropped_count() const override { return capture.dropped_count(); }

private:
	GpuCapture capture;
};

// The game's main viewport, with the Compatibility renderer (OpenGL).
class GlFrameSource : public FrameSource {
public:
	bool is_available(godot::String &r_reason) override { return GlCapture::check_supported(r_reason); }
	bool start(const RecorderSettings &p_settings, FrameSink p_sink, FailureCallback p_on_failure, godot::String &r_reason) override;
	void stop() override { capture.stop(); }
	void set_paused(bool p_paused) override { capture.set_paused(p_paused); }
	bool needs_render_frames() const override { return true; }
	void on_render_frame() override { capture.on_render_frame(); }
	bool shutdown() override { return capture.shutdown(); }
	godot::Dictionary get_stats() const override { return capture.get_stats(); }
	uint64_t dropped_count() const override { return capture.dropped_count(); }
	bool take_cost(int64_t &r_sum_nsec, int64_t &r_frames) override {
		capture.take_cost(r_sum_nsec, r_frames);
		return true;
	}
	void halve_rate() override { capture.halve_rate(); }

private:
	GlCapture capture;
};

// The game's main viewport, with whichever renderer the game uses.
class AutoFrameSource : public FrameSource {
public:
	bool is_available(godot::String &r_reason) override;
	bool start(const RecorderSettings &p_settings, FrameSink p_sink, FailureCallback p_on_failure, godot::String &r_reason) override;
	void stop() override {
		if (active) {
			active->stop();
		}
	}
	void set_paused(bool p_paused) override {
		if (active) {
			active->set_paused(p_paused);
		}
	}
	bool needs_render_frames() const override { return true; }
	void on_render_frame() override {
		if (active) {
			active->on_render_frame();
		}
	}
	bool shutdown() override { return active ? active->shutdown() : true; }
	godot::Dictionary get_stats() const override { return active ? active->get_stats() : godot::Dictionary(); }
	uint64_t dropped_count() const override { return active ? active->dropped_count() : 0; }
	bool take_cost(int64_t &r_sum_nsec, int64_t &r_frames) override {
		if (active) {
			return active->take_cost(r_sum_nsec, r_frames);
		}
		r_sum_nsec = 0;
		r_frames = 0;
		return false;
	}
	void halve_rate() override {
		if (active) {
			active->halve_rate();
		}
	}

private:
	FrameSource *_pick(godot::String &r_reason);

	RdFrameSource gpu;
	GlFrameSource opengl;
	FrameSource *active = nullptr;
};

#ifdef DEBUG_ENABLED
// Test source: a moving test pattern generated on its own thread, at the
// requested rate and size (16:9). Used by the headless tests only.
class SyntheticFrameSource : public FrameSource {
public:
	~SyntheticFrameSource() override { shutdown(); }
	bool is_available(godot::String &r_reason) override {
		r_reason = "";
		return true;
	}
	bool start(const RecorderSettings &p_settings, FrameSink p_sink, FailureCallback p_on_failure, godot::String &r_reason) override;
	void stop() override { quit = true; }
	void set_paused(bool p_paused) override { paused = p_paused; }
	bool shutdown() override;
	godot::Dictionary get_stats() const override;

private:
	void _loop(RecorderSettings p_settings, FrameSink p_sink);

	std::thread thread;
	std::atomic<bool> quit{ false };
	std::atomic<bool> paused{ false };
	std::atomic<uint64_t> frames{ 0 };
};
#endif // DEBUG_ENABLED

// Capture + H.264 encoder + ring buffer + MP4 clips.
class EncodingBackend : public Backend {
public:
	EncodingBackend(std::unique_ptr<FrameSource> p_source, std::unique_ptr<Encoder> p_encoder);

	godot::String file_extension() const override { return "mp4"; }
	bool is_available(godot::String &r_reason) override { return source->is_available(r_reason) && encoder->is_available(r_reason); }
	bool start(const RecorderSettings &p_settings, godot::String &r_reason) override;
	void stop() override { source->stop(); }
	void set_paused(bool p_paused) override { source->set_paused(p_paused); }
	bool write_clip(double p_seconds, const godot::Ref<godot::FileAccess> &p_file, ClipMetadata &r_meta, godot::String &r_reason,
			const std::atomic<bool> &p_abort) override;
	bool write_segment(const godot::Ref<godot::FileAccess> &p_file, ClipMetadata &r_meta, godot::String &r_reason,
			const std::atomic<bool> &p_abort) override;

	bool needs_render_frames() const override { return source->needs_render_frames(); }
	void on_render_frame() override { source->on_render_frame(); }
	bool shutdown() override { return source->shutdown(); }
	bool take_render_cost(int64_t &r_sum_nsec, int64_t &r_frames) override { return source->take_cost(r_sum_nsec, r_frames); }
	void reduce_capture_rate() override { source->halve_rate(); }
	godot::Dictionary get_debug_stats() const override;

private:
	void _on_frame(const uint8_t *p_data, size_t p_row_pitch, int p_width, int p_height, int64_t p_capture_usec);
	bool _write_snapshot(const PacketRing::Snapshot &p_snapshot, const godot::Ref<godot::FileAccess> &p_file, ClipMetadata &r_meta,
			godot::String &r_reason, const std::atomic<bool> &p_abort);

	std::unique_ptr<FrameSource> source;
	std::unique_ptr<Encoder> encoder;
	PacketRing ring;
	RecorderSettings settings;

	// Encoder thread (the source's sink thread).
	bool encoder_open = false;
	bool encoder_failed = false;
	ParameterSets sets;
	std::vector<Encoder::Output> outputs;
	uint64_t dropped_seen = 0;
	DurationHistogram encode_time;
	std::atomic<uint64_t> encoded_frames{ 0 };
	std::atomic<int> width{ 0 };
	std::atomic<int> height{ 0 };
	// Capture times are on the steady clock; the API speaks Time.get_ticks_msec().
	std::atomic<int64_t> ticks_offset_usec{ 0 };
	// Segments: start of the next one (writer thread, reset by start()).
	std::atomic<int64_t> segment_cursor_usec{ 0 };
};

} // namespace playtrail
