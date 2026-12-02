#pragma once

// Capture of the main viewport with the Compatibility renderer (OpenGL 3.3),
// docs/architecture.md §3.2. On the render thread, with Godot's context
// current: a scaled blit of the viewport texture into our framebuffer, then an
// asynchronous glReadPixels into a pixel buffer object, with a fence. A later
// frame maps the buffer once its fence has passed (checked without waiting);
// a reader thread converts the RGBA pixels to NV12 and hands them to the sink;
// the following frame unmaps the buffer. The render thread never waits, and
// restores every piece of GL state it touches.

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/rid.hpp>
#include <godot_cpp/variant/string.hpp>

#include "gl_api.h"
#include "gpu_capture.h" // DurationHistogram, VulkanCapture::FrameSink

namespace playtrail {

class GlCapture {
public:
	using FrameSink = VulkanCapture::FrameSink;
	using FailureCallback = VulkanCapture::FailureCallback;

	~GlCapture();

	// Main thread, cheap: is the Compatibility renderer running on desktop OpenGL?
	static bool check_supported(godot::String &r_reason);

	void start(const VulkanCapture::Settings &p_settings, godot::RID p_viewport, FrameSink p_sink, FailureCallback p_on_failure);
	void stop() { wanted = false; }
	void set_paused(bool p_paused) { paused = p_paused; }
	void halve_rate() { rate_divisor.store(rate_divisor.load() * 2); }
	uint64_t dropped_count() const { return dropped.load(); }
	void take_cost(int64_t &r_sum_nsec, int64_t &r_frames) {
		r_sum_nsec = cost_sum_nsec.exchange(0);
		r_frames = cost_frames.exchange(0);
	}

	// Render thread, once per frame.
	void on_render_frame();

	godot::Dictionary get_stats() const;
	bool shutdown();

private:
	enum SlotState : int {
		SLOT_FREE = 0,
		SLOT_GPU = 1, // read pixels issued, fence pending
		SLOT_READY = 2, // mapped, for the reader
		SLOT_READING = 3,
		SLOT_DONE = 4, // read, to unmap on the render thread
	};

	struct Slot {
		GLuint pbo = 0;
		GLsync fence = nullptr;
		const uint8_t *mapped = nullptr;
		int64_t capture_usec = 0;
		std::atomic<int> state{ SLOT_FREE };
	};

	struct SavedState {
		GLint read_fb = 0;
		GLint draw_fb = 0;
		GLint pack_buffer = 0;
		GLint pack_alignment = 4;
		GLint texture_2d = 0;
		GLint renderbuffer = 0;
		bool scissor = false;
	};

	bool _initialize();
	void _fail(const godot::String &p_reason);
	void _save(SavedState &r_state);
	void _restore(const SavedState &p_state);
	bool _capture(Slot &p_slot, int64_t p_now_usec);
	void _release();
	void _reader_loop();

	std::atomic<bool> wanted{ false };
	std::atomic<bool> paused{ false };
	std::atomic<int> rate_divisor{ 1 };
	std::mutex request_mutex;
	VulkanCapture::Settings settings;
	godot::RID viewport;
	FrameSink sink;
	FailureCallback on_failure;

	// Render thread.
	bool running = false;
	bool failed = false;
	godot::String failure_reason;
	GlApi gl;
	bool gl_loaded = false;
	GLuint read_fbo = 0;
	GLuint draw_fbo = 0;
	GLuint color_rb = 0;
	GLuint attached_texture = 0;
	int width = 0;
	int height = 0;
	int source_width = 0;
	int source_height = 0;
	int64_t next_capture_usec = 0;
	int64_t period_usec = 33333;
	std::unique_ptr<Slot[]> slots;
	int slot_count = 0;

	// Reader thread.
	std::thread reader;
	std::atomic<bool> reader_quit{ false };
	std::atomic<bool> reader_done{ true };

	// Stats.
	DurationHistogram frame_handler;
	DurationHistogram capture_handler;
	DurationHistogram convert_time;
	std::atomic<uint64_t> captures{ 0 };
	std::atomic<uint64_t> dropped{ 0 };
	std::atomic<uint64_t> frames_read{ 0 };
	std::atomic<int64_t> cost_sum_nsec{ 0 };
	std::atomic<int64_t> cost_frames{ 0 };
};

} // namespace playtrail
