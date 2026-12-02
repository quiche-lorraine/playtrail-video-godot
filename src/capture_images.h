#pragma once

// The images the GPU capture writes into: owned by the extension, readable by
// the CPU without a copy on the render thread, and wrapped for Godot with
// RenderingDevice::texture_create_from_extension(). One implementation per
// rendering driver (Vulkan, Direct3D 12); everything else in GpuCapture is
// shared.

#include <cstddef>
#include <cstdint>
#include <memory>

#include <godot_cpp/classes/rendering_device.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/string.hpp>

namespace playtrail {

class CaptureImages {
public:
	virtual ~CaptureImages() = default;

	// Render thread: reads the driver handles from Godot's RenderingDevice.
	virtual bool init(godot::RenderingDevice *p_rd, godot::String &r_error) = 0;
	// Builder thread: p_count single-channel images (R8) of p_width x p_height.
	virtual bool create(int p_count, int p_width, int p_height, godot::String &r_error) = 0;
	// The native handle given to texture_create_from_extension().
	virtual uint64_t native_handle(int p_index) const = 0;
	// Reader thread, once the GPU is done with the image: its pixels, valid
	// until the next call to read().
	virtual const uint8_t *read(int p_index, size_t &r_row_pitch) = 0;
	// Extension shutdown: waits for the GPU to be done with every image.
	// Returns false if it did not finish in time: the images must then be kept.
	virtual bool wait_idle() = 0;
	// Releases the images, once the GPU is done with them.
	virtual void destroy() = 0;
	virtual void add_stats(godot::Dictionary &r_stats) const {}
};

// The images for this rendering driver ("vulkan", "d3d12"), or nullptr.
std::unique_ptr<CaptureImages> make_capture_images(const godot::String &p_driver);

} // namespace playtrail
