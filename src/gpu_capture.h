#pragma once

// V2 prototype: direct GPU capture of the main viewport (Vulkan only).
//
// On the render thread, once per captured frame, a compute shader samples the
// viewport texture and writes an NV12 image (BT.709, limited range) into one
// of a few images that the extension owns: linear tiling, host-visible memory,
// wrapped for Godot with RenderingDevice::texture_create_from_extension().
// Godot records the dispatch in its own frame and handles the barriers.
//
// The render thread never waits: a slot is considered written once Godot has
// waited for the fence of the frame that used it (frame queue size + 1 frames
// later). A worker thread then copies it to CPU memory.

#include <atomic>
#include <cstdint>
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

class GpuCapture {
public:
	struct Settings {
		int height = 720;
		double fps = 30.0;
		int slots = 4;
	};

	GpuCapture() = default;
	~GpuCapture();

	// Main thread. The viewport is the root window's viewport RID. Returns false
	// (and disables capture for the session) when this renderer is not supported.
	bool start(const Settings &p_settings, godot::RID p_viewport);
	// Main thread. Resources are released on the following frames, without waiting.
	void stop();
	bool is_active() const { return active.load(); }

	// Render thread, once per frame, after the frame was submitted.
	void on_frame_post_draw();

	// Main thread.
	godot::Dictionary get_stats() const;
	// Main thread, debug only: the last frame read back, as NV12 bytes.
	bool get_last_frame(godot::PackedByteArray &r_nv12, int &r_width, int &r_height) const;

	// Extension shutdown: stops the worker, waits for the GPU to be idle and releases everything.
	void shutdown();

private:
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
		std::atomic<int> state{ SLOT_FREE };
	};

	bool _initialize();
	void _fail(const godot::String &p_reason);
	void _release_rd_resources();
	void _destroy_vk_objects();
	bool _record_capture(Slot &p_slot);
	void _worker_loop();

	Settings settings;
	godot::RID viewport;

	std::atomic<bool> active{ false };
	std::atomic<bool> stop_requested{ false };
	bool initialized = false;
	bool failed = false;
	godot::String failure_reason;

	godot::RenderingDevice *rd = nullptr;
	VkApi vk;
	VkDevice device = VK_NULL_HANDLE;
	bool memory_coherent = false;
	bool memory_cached = false;

	int width = 0;
	int height = 0;
	uint64_t latency_frames = 3;

	godot::RID shader;
	godot::RID pipeline;
	godot::RID sampler;
	godot::PackedByteArray push_constant;
	std::unique_ptr<Slot[]> slots;
	int slot_count = 0;

	// Render thread clock.
	uint64_t frame_counter = 0;
	int64_t next_capture_usec = 0;
	int64_t period_usec = 33333;
	// Pending destruction of Vulkan objects after stop.
	uint64_t destroy_at_frame = 0;
	bool destroy_pending = false;

	// Worker.
	std::thread worker;
	std::atomic<bool> worker_quit{ false };
	std::atomic<bool> worker_done{ true };

	mutable std::mutex last_frame_mutex;
	std::vector<uint8_t> last_frame;

	// Stats.
	DurationHistogram frame_handler; // every frame while active, capture or not
	DurationHistogram capture_handler; // frames that recorded a capture
	DurationHistogram readback; // worker copy of one frame
	std::atomic<uint64_t> frames{ 0 };
	std::atomic<uint64_t> captures{ 0 };
	std::atomic<uint64_t> dropped{ 0 };
	std::atomic<uint64_t> frames_read{ 0 };
	std::atomic<int64_t> init_usec{ 0 };
};

} // namespace playtrail
