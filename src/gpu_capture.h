#pragma once

// Direct GPU capture of the main viewport on Vulkan (docs/architecture.md §3.1).
//
// On the render thread, once per captured frame, a compute shader samples the
// viewport texture and writes an NV12 image (BT.709, limited range) into one
// of a few images that the extension owns: linear tiling, host-visible memory,
// wrapped for Godot with RenderingDevice::texture_create_from_extension().
// Godot records the dispatch in its own frame and handles the barriers.
//
// The render thread never waits and never does heavy work:
// - start-up (Vulkan images, SPIR-V compilation, pipeline) runs on a builder
//   thread; the render thread only polls it;
// - a slot is considered written once Godot has waited for the fence of the
//   frame that used it (frame queue size + 1 frames later); a reader thread
//   then hands it to the frame sink (the encoder), straight from GPU memory.

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <godot_cpp/classes/rendering_device.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/packed_byte_array.hpp>
#include <godot_cpp/variant/rid.hpp>
#include <godot_cpp/variant/string.hpp>

#include "vk_api.h"

namespace playtrail {

// Lock-free histogram of durations, 0.1 us buckets up to 2 ms (last bucket = overflow).
class DurationHistogram {
public:
	static constexpr int BUCKETS = 20001;

	void add(int64_t p_nsec);
	void reset();
	uint64_t count() const { return total_count.load(std::memory_order_relaxed); }
	double mean_usec() const;
	double percentile_usec(double p_fraction) const;
	double max_usec() const { return max_nsec.load(std::memory_order_relaxed) / 1000.0; }

private:
	std::atomic<uint32_t> buckets[BUCKETS] = {};
	std::atomic<uint64_t> total_count{ 0 };
	std::atomic<uint64_t> total_nsec{ 0 };
	std::atomic<int64_t> max_nsec{ 0 };
};

class VulkanCapture {
public:
	struct Settings {
		int height = 720;
		double fps = 30.0;
		int slots = 4;
	};

	// Called on the reader thread for each captured frame. The NV12 image
	// (Y plane then interleaved UV plane, both with p_row_pitch bytes per row)
	// is only valid during the call.
	using FrameSink = std::function<void(const uint8_t *p_data, size_t p_row_pitch, int p_width, int p_height, int64_t p_capture_usec)>;
	// Called once, from the render thread, when capture fails for good.
	using FailureCallback = std::function<void(const godot::String &)>;

	VulkanCapture() = default;
	~VulkanCapture();

	// Main thread, cheap: is there a Vulkan RenderingDevice at all?
	static bool check_supported(godot::String &r_reason);

	// Main thread. Capture starts on the next frames, without waiting.
	void start(const Settings &p_settings, godot::RID p_viewport, FrameSink p_sink, FailureCallback p_on_failure);
	// Main thread. Resources are released on the following frames, without waiting.
	void stop();
	// Main thread. While paused, nothing is captured (performance guard).
	void set_paused(bool p_paused) { paused = p_paused; }

	// Render thread, once per frame, after the frame was submitted.
	void on_render_frame();

	// Any thread: frames dropped because every slot was busy (encoder late).
	uint64_t dropped_count() const { return dropped.load(); }
	// Main thread: render-thread time spent by the capture since the last
	// call (performance guard).
	void take_cost(int64_t &r_sum_nsec, int64_t &r_frames) {
		r_sum_nsec = cost_sum_nsec.exchange(0);
		r_frames = cost_frames.exchange(0);
	}
	// Main thread: capture every other frame from now on (performance guard).
	void halve_rate() { rate_divisor.store(rate_divisor.load() * 2); }

	// Main thread.
	godot::Dictionary get_stats() const;
	void set_keep_last_frame(bool p_keep) { keep_last_frame = p_keep; }
	bool get_last_frame(godot::PackedByteArray &r_nv12, int &r_width, int &r_height) const;

	// Extension shutdown (SCENE level, before Godot finalizes the RenderingDevice).
	// Returns false if the reader thread had to be left running (stuck in the
	// encoder): the capture images are then kept, never freed.
	bool shutdown();

private:
	enum Phase {
		PHASE_IDLE,
		PHASE_PREPARING, // render thread: query handles and sizes, launch the builder
		PHASE_BUILDING, // builder thread at work
		PHASE_RUNNING,
		PHASE_RELEASING, // waiting for the GPU to be done with our images
	};

	enum SlotState : int {
		SLOT_FREE = 0,
		SLOT_GPU = 1,
		SLOT_READY = 2,
		SLOT_READING = 3,
	};

	struct Slot {
		VkImage image = VK_NULL_HANDLE;
		VkDeviceMemory memory = VK_NULL_HANDLE;
		uint8_t *mapped = nullptr;
		VkDeviceSize offset = 0;
		VkDeviceSize row_pitch = 0;
		godot::RID texture;
		godot::RID uniform_set;
		godot::RID uniform_set_source;
		uint64_t submit_frame = 0;
		int64_t capture_usec = 0;
		std::atomic<int> state{ SLOT_FREE };
	};

	void _fail(const godot::String &p_reason);
	void _prepare();
	void _build(); // builder thread
	bool _wrap_slots();
	void _update_content_rect(int p_source_width, int p_source_height);
	bool _record_capture(Slot &p_slot, const godot::RID &p_source);
	void _release_rd_resources();
	void _destroy_vk_objects();
	void _reader_loop();

	// Main thread requests.
	std::atomic<bool> wanted{ false };
	std::atomic<bool> paused{ false };
	std::mutex request_mutex;
	Settings settings;
	godot::RID viewport;
	FrameSink sink;
	FailureCallback on_failure;

	// Render thread state.
	Phase phase = PHASE_IDLE;
	bool failed = false;
	godot::String failure_reason;
	godot::RenderingDevice *rd = nullptr;
	VkApi vk;
	VkInstance instance = VK_NULL_HANDLE;
	VkPhysicalDevice physical = VK_NULL_HANDLE;
	VkDevice device = VK_NULL_HANDLE;
	int width = 0;
	int height = 0;
	int source_width = 0;
	int source_height = 0;
	uint64_t latency_frames = 3;
	uint64_t frame_counter = 0;
	uint64_t release_at_frame = 0;
	int64_t next_capture_usec = 0;
	int64_t period_usec = 33333;
	godot::PackedByteArray push_constant;
	godot::RID last_source;

	// Built by the builder thread, read by the render thread once it is done.
	std::thread builder;
	std::atomic<bool> builder_done{ false };
	godot::String builder_error;
	godot::RID shader;
	godot::RID pipeline;
	godot::RID sampler;
	bool memory_coherent = false;
	bool memory_cached = false;
	std::unique_ptr<Slot[]> slots;
	int slot_count = 0;

	// Reader thread.
	std::thread reader;
	std::atomic<bool> reader_quit{ false };
	std::atomic<bool> reader_done{ true };
	std::atomic<bool> keep_last_frame{ false };
	mutable std::mutex last_frame_mutex;
	std::vector<uint8_t> last_frame;

	// Stats.
	DurationHistogram frame_handler; // every render-thread step while active, start-up included
	DurationHistogram capture_handler; // frames that recorded a capture
	DurationHistogram startup_handler; // start-up steps only
	DurationHistogram sink_time; // reader: frame handed to the sink
	std::atomic<uint64_t> captures{ 0 };
	std::atomic<uint64_t> dropped{ 0 };
	std::atomic<uint64_t> frames_read{ 0 };
	std::atomic<int64_t> builder_usec{ 0 };
	std::atomic<int64_t> cost_sum_nsec{ 0 };
	std::atomic<int64_t> cost_frames{ 0 };
	std::atomic<int> rate_divisor{ 1 };
};

} // namespace playtrail
