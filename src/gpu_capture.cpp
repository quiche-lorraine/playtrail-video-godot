#include "gpu_capture.h"

#include "thread_util.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/rd_sampler_state.hpp>
#include <godot_cpp/classes/rd_shader_source.hpp>
#include <godot_cpp/classes/rd_shader_spirv.hpp>
#include <godot_cpp/classes/rd_texture_format.hpp>
#include <godot_cpp/classes/rd_uniform.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/variant/typed_array.hpp>

using namespace godot;

namespace playtrail {

namespace {

int64_t now_usec() {
	return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int64_t now_nsec() {
	return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// One invocation per 2x2 block: four luma samples, one averaged chroma pair.
// The viewport holds gamma-encoded colours, which is what BT.709 expects.
// Outside the content rectangle (letterbox), the picture is black.
const char *NV12_SHADER = R"GLSL(
#version 450

layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

layout(set = 0, binding = 0) uniform sampler2D source_image;
layout(set = 0, binding = 1, r8) uniform restrict writeonly image2D nv12_image;

layout(push_constant, std430) uniform Params {
	vec2 size; // output size, in pixels
	vec2 content_offset; // content rectangle inside the output
	vec2 content_size;
	vec2 reserved;
} params;

vec3 rgb_to_yuv709_limited(vec3 c) {
	return vec3(
			16.0 / 255.0 + dot(c, vec3(0.1826, 0.6142, 0.0620)),
			128.0 / 255.0 + dot(c, vec3(-0.1006, -0.3386, 0.4392)),
			128.0 / 255.0 + dot(c, vec3(0.4392, -0.3989, -0.0403)));
}

void main() {
	ivec2 block = ivec2(gl_GlobalInvocationID.xy);
	ivec2 size = ivec2(params.size);
	if (block.x * 2 >= size.x || block.y * 2 >= size.y) {
		return;
	}
	vec2 chroma = vec2(0.0);
	for (int dy = 0; dy < 2; dy++) {
		for (int dx = 0; dx < 2; dx++) {
			ivec2 p = block * 2 + ivec2(dx, dy);
			vec2 uv = (vec2(p) + 0.5 - params.content_offset) / params.content_size;
			vec3 rgb = vec3(0.0);
			if (all(greaterThanEqual(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)))) {
				rgb = clamp(textureLod(source_image, uv, 0.0).rgb, 0.0, 1.0);
			}
			vec3 yuv = rgb_to_yuv709_limited(rgb);
			imageStore(nv12_image, p, vec4(yuv.x));
			chroma += yuv.yz;
		}
	}
	chroma *= 0.25;
	imageStore(nv12_image, ivec2(block.x * 2, size.y + block.y), vec4(chroma.x));
	imageStore(nv12_image, ivec2(block.x * 2 + 1, size.y + block.y), vec4(chroma.y));
}
)GLSL";

} // namespace

// --- DurationHistogram -------------------------------------------------------

void DurationHistogram::add(int64_t p_nsec) {
	int64_t bucket = p_nsec / 100;
	if (bucket < 0) {
		bucket = 0;
	}
	if (bucket >= BUCKETS) {
		bucket = BUCKETS - 1;
	}
	buckets[bucket].fetch_add(1, std::memory_order_relaxed);
	total_count.fetch_add(1, std::memory_order_relaxed);
	total_nsec.fetch_add(uint64_t(p_nsec > 0 ? p_nsec : 0), std::memory_order_relaxed);
	int64_t prev = max_nsec.load(std::memory_order_relaxed);
	while (p_nsec > prev && !max_nsec.compare_exchange_weak(prev, p_nsec, std::memory_order_relaxed)) {
	}
}

void DurationHistogram::reset() {
	for (auto &b : buckets) {
		b.store(0, std::memory_order_relaxed);
	}
	total_count.store(0);
	total_nsec.store(0);
	max_nsec.store(0);
}

double DurationHistogram::mean_usec() const {
	uint64_t n = total_count.load(std::memory_order_relaxed);
	return n == 0 ? 0.0 : double(total_nsec.load(std::memory_order_relaxed)) / double(n) / 1000.0;
}

double DurationHistogram::percentile_usec(double p_fraction) const {
	uint64_t n = total_count.load(std::memory_order_relaxed);
	if (n == 0) {
		return 0.0;
	}
	uint64_t target = uint64_t(double(n) * p_fraction);
	uint64_t seen = 0;
	for (int i = 0; i < BUCKETS; i++) {
		seen += buckets[i].load(std::memory_order_relaxed);
		if (seen > target) {
			return (i + 1) * 0.1; // upper edge of the bucket
		}
	}
	return (BUCKETS)*0.1;
}

// --- VulkanCapture -----------------------------------------------------------

VulkanCapture::~VulkanCapture() {
	shutdown();
}

bool VulkanCapture::check_supported(String &r_reason) {
	RenderingServer *rs = RenderingServer::get_singleton();
	if (rs == nullptr || rs->get_rendering_device() == nullptr) {
		r_reason = "no RenderingDevice, the Compatibility renderer is not supported yet";
		return false;
	}
	if (rs->get_current_rendering_driver_name() != "vulkan") {
		r_reason = "rendering driver '" + rs->get_current_rendering_driver_name() + "' is not supported yet";
		return false;
	}
	r_reason = "";
	return true;
}

void VulkanCapture::start(const Settings &p_settings, RID p_viewport, FrameSink p_sink, FailureCallback p_on_failure) {
	std::lock_guard<std::mutex> lock(request_mutex);
	settings = p_settings;
	viewport = p_viewport;
	sink = std::move(p_sink);
	on_failure = std::move(p_on_failure);
	frame_handler.reset();
	capture_handler.reset();
	startup_handler.reset();
	cost_sum_nsec = 0;
	cost_frames = 0;
	rate_divisor = 1;
	sink_time.reset();
	captures = 0;
	dropped = 0;
	frames_read = 0;
	wanted = true;
}

void VulkanCapture::stop() {
	wanted = false;
}

void VulkanCapture::_fail(const String &p_reason) {
	if (!failed) {
		failed = true;
		failure_reason = p_reason;
		FailureCallback callback;
		{
			std::lock_guard<std::mutex> lock(request_mutex);
			callback = on_failure;
		}
		if (callback) {
			callback(p_reason);
		}
	}
	wanted = false;
}

void VulkanCapture::_prepare() {
	RenderingServer *rs = RenderingServer::get_singleton();
	String reason;
	if (!check_supported(reason)) {
		_fail(reason);
		return;
	}
	rd = rs->get_rendering_device();
	instance = reinterpret_cast<VkInstance>(rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_TOPMOST_OBJECT, RID(), 0));
	physical = reinterpret_cast<VkPhysicalDevice>(rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_PHYSICAL_DEVICE, RID(), 0));
	device = reinterpret_cast<VkDevice>(rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_LOGICAL_DEVICE, RID(), 0));
	if (instance == VK_NULL_HANDLE || physical == VK_NULL_HANDLE || device == VK_NULL_HANDLE) {
		_fail("Vulkan handles not available");
		return;
	}

	Settings s;
	RID vp;
	{
		std::lock_guard<std::mutex> lock(request_mutex);
		s = settings;
		vp = viewport;
	}
	const RID source = rs->texture_get_rd_texture(rs->viewport_get_texture(vp));
	if (!source.is_valid()) {
		_fail("viewport texture not found");
		return;
	}
	Ref<RDTextureFormat> format = rd->texture_get_format(source);
	source_width = int(format->get_width());
	source_height = int(format->get_height());

	// Output size, fixed for the whole recording (an encoder cannot change it):
	// the requested height, the width from the viewport aspect, both even.
	height = std::min(s.height, source_height) & ~1;
	width = int(double(height) * source_width / std::max(1, source_height) + 0.5) & ~1;
	if (width < 16 || height < 16) {
		_fail("viewport too small");
		return;
	}
	_update_content_rect(source_width, source_height);
	last_source = source;

	period_usec = int64_t(1000000.0 / std::max(1.0, s.fps));
	const int64_t queue_size = int64_t(ProjectSettings::get_singleton()->get_setting("rendering/rendering_device/vsync/frame_queue_size", 2));
	latency_frames = uint64_t(std::max<int64_t>(2, queue_size)) + 1;
	slot_count = std::max(2, s.slots);

	builder_done = false;
	builder_error = "";
	builder = std::thread(&VulkanCapture::_build, this);
	phase = PHASE_BUILDING;
}

void VulkanCapture::_build() {
	const int64_t t0 = now_usec();
	auto finish = [&](const String &p_error) {
		builder_error = p_error;
		builder_usec = now_usec() - t0;
		builder_done.store(true, std::memory_order_release);
	};

	if (!vk.load(instance, device)) {
		finish("Vulkan entry points not found");
		return;
	}

	// The destination: R8, width x height * 3 / 2 (Y plane, then interleaved UV).
	VkFormatProperties format_properties = {};
	vk.GetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R8_UNORM, &format_properties);
	if (!(format_properties.linearTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) {
		finish("linear storage images are not supported by this GPU");
		return;
	}
	const uint32_t image_h = uint32_t(height * 3 / 2);
	VkImageFormatProperties image_properties = {};
	if (vk.GetPhysicalDeviceImageFormatProperties(physical, VK_FORMAT_R8_UNORM, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_LINEAR,
				VK_IMAGE_USAGE_STORAGE_BIT, 0, &image_properties) != VK_SUCCESS ||
			image_properties.maxExtent.width < uint32_t(width) || image_properties.maxExtent.height < image_h) {
		finish("linear storage image of this size not supported");
		return;
	}
	VkPhysicalDeviceMemoryProperties memory_properties = {};
	vk.GetPhysicalDeviceMemoryProperties(physical, &memory_properties);

	slots.reset(new Slot[slot_count]);
	for (int i = 0; i < slot_count; i++) {
		Slot &slot = slots[i];
		VkImageCreateInfo image_info = {};
		image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
		image_info.imageType = VK_IMAGE_TYPE_2D;
		image_info.format = VK_FORMAT_R8_UNORM;
		image_info.extent = { uint32_t(width), image_h, 1 };
		image_info.mipLevels = 1;
		image_info.arrayLayers = 1;
		image_info.samples = VK_SAMPLE_COUNT_1_BIT;
		image_info.tiling = VK_IMAGE_TILING_LINEAR;
		image_info.usage = VK_IMAGE_USAGE_STORAGE_BIT;
		image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		if (vk.CreateImage(device, &image_info, nullptr, &slot.image) != VK_SUCCESS) {
			finish("vkCreateImage failed");
			return;
		}
		VkMemoryRequirements requirements = {};
		vk.GetImageMemoryRequirements(device, slot.image, &requirements);

		// Prefer cached host memory: every byte is read by the CPU.
		const VkMemoryPropertyFlags wanted_flags[] = {
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
			VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
		};
		int32_t type_index = -1;
		VkMemoryPropertyFlags type_flags = 0;
		for (VkMemoryPropertyFlags flags : wanted_flags) {
			for (uint32_t t = 0; t < memory_properties.memoryTypeCount && type_index < 0; t++) {
				if ((requirements.memoryTypeBits & (1u << t)) && (memory_properties.memoryTypes[t].propertyFlags & flags) == flags) {
					type_index = int32_t(t);
					type_flags = memory_properties.memoryTypes[t].propertyFlags;
				}
			}
			if (type_index >= 0) {
				break;
			}
		}
		if (type_index < 0) {
			finish("no host-visible memory for the capture images");
			return;
		}
		memory_coherent = type_flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
		memory_cached = type_flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

		VkMemoryAllocateInfo allocate_info = {};
		allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
		allocate_info.allocationSize = requirements.size;
		allocate_info.memoryTypeIndex = uint32_t(type_index);
		if (vk.AllocateMemory(device, &allocate_info, nullptr, &slot.memory) != VK_SUCCESS ||
				vk.BindImageMemory(device, slot.image, slot.memory, 0) != VK_SUCCESS) {
			finish("capture image memory allocation failed");
			return;
		}
		void *mapped = nullptr;
		if (vk.MapMemory(device, slot.memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
			finish("vkMapMemory failed");
			return;
		}
		slot.mapped = static_cast<uint8_t *>(mapped);
		VkImageSubresource subresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0 };
		VkSubresourceLayout layout = {};
		vk.GetImageSubresourceLayout(device, slot.image, &subresource, &layout);
		slot.offset = layout.offset;
		slot.row_pitch = layout.rowPitch;
	}

	// The shader, its pipeline and the sampler: these RenderingDevice calls are
	// thread-safe, so the slow part (GLSL compilation, driver pipeline
	// compilation) stays off the render thread.
	Ref<RDShaderSource> source;
	source.instantiate();
	source->set_language(RenderingDevice::SHADER_LANGUAGE_GLSL);
	source->set_stage_source(RenderingDevice::SHADER_STAGE_COMPUTE, NV12_SHADER);
	Ref<RDShaderSPIRV> spirv = rd->shader_compile_spirv_from_source(source, true);
	if (spirv.is_null() || !spirv->get_stage_compile_error(RenderingDevice::SHADER_STAGE_COMPUTE).is_empty()) {
		finish("NV12 shader compilation failed");
		return;
	}
	shader = rd->shader_create_from_spirv(spirv, "PlaytrailVideoNV12");
	pipeline = shader.is_valid() ? rd->compute_pipeline_create(shader) : RID();
	if (!pipeline.is_valid()) {
		finish("NV12 pipeline creation failed");
		return;
	}
	Ref<RDSamplerState> sampler_state;
	sampler_state.instantiate();
	sampler_state->set_min_filter(RenderingDevice::SAMPLER_FILTER_LINEAR);
	sampler_state->set_mag_filter(RenderingDevice::SAMPLER_FILTER_LINEAR);
	sampler_state->set_repeat_u(RenderingDevice::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE);
	sampler_state->set_repeat_v(RenderingDevice::SAMPLER_REPEAT_MODE_CLAMP_TO_EDGE);
	sampler = rd->sampler_create(sampler_state);
	finish(sampler.is_valid() ? String() : String("sampler creation failed"));
}

bool VulkanCapture::_wrap_slots() {
	const uint64_t image_h = uint64_t(height) * 3 / 2;
	for (int i = 0; i < slot_count; i++) {
		Slot &slot = slots[i];
		slot.texture = rd->texture_create_from_extension(RenderingDevice::TEXTURE_TYPE_2D, RenderingDevice::DATA_FORMAT_R8_UNORM,
				RenderingDevice::TEXTURE_SAMPLES_1, RenderingDevice::TEXTURE_USAGE_STORAGE_BIT,
				uint64_t(reinterpret_cast<uintptr_t>(slot.image)), uint64_t(width), image_h, 1, 1, 1);
		if (!slot.texture.is_valid()) {
			return false;
		}
		slot.state.store(SLOT_FREE);
	}
	return true;
}

void VulkanCapture::_update_content_rect(int p_source_width, int p_source_height) {
	// Keep the source aspect inside the fixed output size: black bars if needed.
	const double scale = std::min(double(width) / std::max(1, p_source_width), double(height) / std::max(1, p_source_height));
	const double content_w = std::max(2.0, double(p_source_width) * scale);
	const double content_h = std::max(2.0, double(p_source_height) * scale);
	const double offset_x = std::floor((width - content_w) / 4.0) * 2.0; // even, so chroma blocks stay aligned
	const double offset_y = std::floor((height - content_h) / 4.0) * 2.0;
	push_constant.resize(32);
	push_constant.encode_float(0, float(width));
	push_constant.encode_float(4, float(height));
	push_constant.encode_float(8, float(offset_x));
	push_constant.encode_float(12, float(offset_y));
	push_constant.encode_float(16, float(content_w));
	push_constant.encode_float(20, float(content_h));
	push_constant.encode_float(24, 0.0f);
	push_constant.encode_float(28, 0.0f);
	source_width = p_source_width;
	source_height = p_source_height;
}

bool VulkanCapture::_record_capture(Slot &p_slot, const RID &p_source) {
	if (p_source != last_source) {
		// The viewport was resized (or recreated): new aspect, same output size.
		Ref<RDTextureFormat> format = rd->texture_get_format(p_source);
		if (format.is_valid() && (int(format->get_width()) != source_width || int(format->get_height()) != source_height)) {
			_update_content_rect(int(format->get_width()), int(format->get_height()));
		}
		last_source = p_source;
	}
	if (!p_slot.uniform_set.is_valid() || p_slot.uniform_set_source != p_source || !rd->uniform_set_is_valid(p_slot.uniform_set)) {
		if (p_slot.uniform_set.is_valid() && rd->uniform_set_is_valid(p_slot.uniform_set)) {
			rd->free_rid(p_slot.uniform_set);
		}
		Ref<RDUniform> source_uniform;
		source_uniform.instantiate();
		source_uniform->set_uniform_type(RenderingDevice::UNIFORM_TYPE_SAMPLER_WITH_TEXTURE);
		source_uniform->set_binding(0);
		source_uniform->add_id(sampler);
		source_uniform->add_id(p_source);
		Ref<RDUniform> target_uniform;
		target_uniform.instantiate();
		target_uniform->set_uniform_type(RenderingDevice::UNIFORM_TYPE_IMAGE);
		target_uniform->set_binding(1);
		target_uniform->add_id(p_slot.texture);
		TypedArray<RDUniform> uniforms;
		uniforms.push_back(source_uniform);
		uniforms.push_back(target_uniform);
		p_slot.uniform_set = rd->uniform_set_create(uniforms, shader, 0);
		p_slot.uniform_set_source = p_source;
		if (!p_slot.uniform_set.is_valid()) {
			return false;
		}
	}

	const int64_t list = rd->compute_list_begin();
	rd->compute_list_bind_compute_pipeline(list, pipeline);
	rd->compute_list_bind_uniform_set(list, p_slot.uniform_set, 0);
	rd->compute_list_set_push_constant(list, push_constant, uint32_t(push_constant.size()));
	rd->compute_list_dispatch(list, uint32_t((width / 2 + 7) / 8), uint32_t((height / 2 + 7) / 8), 1);
	rd->compute_list_end();
	return true;
}

void VulkanCapture::on_render_frame() {
	const int64_t t0 = now_nsec();
	frame_counter++;
	bool timed = false;
	bool startup = false;
	bool captured = false;

	switch (phase) {
		case PHASE_IDLE: {
			if (wanted.load() && !failed) {
				timed = true;
				startup = true;
				_prepare();
				if (phase != PHASE_BUILDING && slot_count == 0) {
					phase = PHASE_IDLE; // failed before anything was created
				}
			}
		} break;

		case PHASE_PREPARING:
			break;

		case PHASE_BUILDING: {
			timed = true;
			startup = true;
			if (!builder_done.load(std::memory_order_acquire)) {
				break;
			}
			builder.join(); // already returned: no wait
			if (!builder_error.is_empty()) {
				_fail(builder_error);
			} else if (wanted.load() && !_wrap_slots()) {
				_fail("texture_create_from_extension failed");
			}
			if (!wanted.load()) {
				_release_rd_resources();
				release_at_frame = frame_counter + latency_frames;
				phase = PHASE_RELEASING;
				break;
			}
			reader_quit = false;
			reader_done = false;
			reader = std::thread(&VulkanCapture::_reader_loop, this);
			next_capture_usec = now_usec();
			phase = PHASE_RUNNING;
		} break;

		case PHASE_RUNNING: {
			timed = true;
			if (!wanted.load()) {
				_release_rd_resources();
				reader_quit = true;
				release_at_frame = frame_counter + latency_frames;
				phase = PHASE_RELEASING;
				break;
			}
			// Slots whose frame fence Godot has waited for are ready to read.
			for (int i = 0; i < slot_count; i++) {
				Slot &slot = slots[i];
				if (slot.state.load(std::memory_order_acquire) == SLOT_GPU && frame_counter >= slot.submit_frame + latency_frames) {
					slot.state.store(SLOT_READY, std::memory_order_release);
				}
			}
			const int64_t now = now_usec();
			if (paused.load() || now < next_capture_usec) {
				break;
			}
			const int64_t period = period_usec * rate_divisor.load();
			next_capture_usec += period;
			if (next_capture_usec < now) {
				next_capture_usec = now + period; // the game is slower than the capture rate
			}
			Slot *free_slot = nullptr;
			for (int i = 0; i < slot_count && free_slot == nullptr; i++) {
				if (slots[i].state.load(std::memory_order_acquire) == SLOT_FREE) {
					free_slot = &slots[i];
				}
			}
			if (free_slot == nullptr) {
				dropped.fetch_add(1); // the reader (encoder) is late: drop, never wait
				break;
			}
			RenderingServer *rs = RenderingServer::get_singleton();
			RID vp;
			{
				std::lock_guard<std::mutex> lock(request_mutex);
				vp = viewport;
			}
			const RID source = rs->texture_get_rd_texture(rs->viewport_get_texture(vp));
			if (!source.is_valid() || !_record_capture(*free_slot, source)) {
				_fail("capture dispatch failed");
				break;
			}
			free_slot->submit_frame = frame_counter;
			free_slot->capture_usec = now;
			free_slot->state.store(SLOT_GPU, std::memory_order_release);
			captures.fetch_add(1);
			captured = true;
		} break;

		case PHASE_RELEASING: {
			if (frame_counter >= release_at_frame && reader_done.load()) {
				if (reader.joinable()) {
					reader.join(); // already returned: no wait
				}
				_destroy_vk_objects();
				phase = PHASE_IDLE;
			}
		} break;
	}

	if (timed) {
		const int64_t elapsed = now_nsec() - t0;
		cost_sum_nsec.fetch_add(elapsed);
		cost_frames.fetch_add(1);
		frame_handler.add(elapsed);
		if (startup) {
			startup_handler.add(elapsed);
		}
		if (captured) {
			capture_handler.add(elapsed);
		}
	}
}

void VulkanCapture::_reader_loop() {
	const int rows = height * 3 / 2;
	const size_t frame_bytes = size_t(width) * size_t(rows);
	FrameSink frame_sink;
	{
		std::lock_guard<std::mutex> lock(request_mutex);
		frame_sink = sink;
	}
	while (!reader_quit.load()) {
		bool did_work = false;
		for (int i = 0; i < slot_count; i++) {
			Slot &slot = slots[i];
			int expected = SLOT_READY;
			if (!slot.state.compare_exchange_strong(expected, SLOT_READING, std::memory_order_acq_rel)) {
				continue;
			}
			if (!memory_coherent) {
				VkMappedMemoryRange range = {};
				range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
				range.memory = slot.memory;
				range.offset = 0;
				range.size = VK_WHOLE_SIZE;
				vk.InvalidateMappedMemoryRanges(device, 1, &range);
			}
			const uint8_t *data = slot.mapped + slot.offset;
			const int64_t t0 = now_nsec();
			if (frame_sink) {
				frame_sink(data, size_t(slot.row_pitch), width, height, slot.capture_usec);
			}
			sink_time.add(now_nsec() - t0);
			if (keep_last_frame.load()) {
				std::lock_guard<std::mutex> lock(last_frame_mutex);
				last_frame.resize(frame_bytes);
				for (int y = 0; y < rows; y++) {
					std::memcpy(last_frame.data() + size_t(y) * size_t(width), data + size_t(y) * slot.row_pitch, size_t(width));
				}
			}
			slot.state.store(SLOT_FREE, std::memory_order_release);
			frames_read.fetch_add(1);
			did_work = true;
		}
		if (!did_work) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}
	reader_done = true;
}

void VulkanCapture::_release_rd_resources() {
	if (rd == nullptr) {
		return;
	}
	// RenderingDevice defers the actual destruction until the GPU is done.
	for (int i = 0; i < slot_count && slots; i++) {
		Slot &slot = slots[i];
		if (slot.uniform_set.is_valid() && rd->uniform_set_is_valid(slot.uniform_set)) {
			rd->free_rid(slot.uniform_set);
		}
		slot.uniform_set = RID();
		slot.uniform_set_source = RID();
		if (slot.texture.is_valid()) {
			rd->free_rid(slot.texture);
		}
		slot.texture = RID();
	}
	if (pipeline.is_valid()) {
		rd->free_rid(pipeline);
		pipeline = RID();
	}
	if (shader.is_valid()) {
		rd->free_rid(shader);
		shader = RID();
	}
	if (sampler.is_valid()) {
		rd->free_rid(sampler);
		sampler = RID();
	}
	last_source = RID();
}

void VulkanCapture::_destroy_vk_objects() {
	for (int i = 0; i < slot_count && slots; i++) {
		Slot &slot = slots[i];
		if (slot.mapped != nullptr) {
			vk.UnmapMemory(device, slot.memory);
			slot.mapped = nullptr;
		}
		if (slot.image != VK_NULL_HANDLE) {
			vk.DestroyImage(device, slot.image, nullptr);
			slot.image = VK_NULL_HANDLE;
		}
		if (slot.memory != VK_NULL_HANDLE) {
			vk.FreeMemory(device, slot.memory, nullptr);
			slot.memory = VK_NULL_HANDLE;
		}
	}
	slots.reset();
	slot_count = 0;
}

bool VulkanCapture::shutdown() {
	// Called at extension shutdown (SCENE level), before Godot finalizes the
	// RenderingDevice: the Vulkan device is still alive and no frame is being
	// rendered any more.
	wanted = false;
	if (builder.joinable()) {
		builder.join(); // bounded: the shader compilation, only if quitting during start-up
	}
	reader_quit = true;
	// The loop sleeps at most 1 ms between checks, but the sink (encoder) may
	// be stuck in a driver: never wait more than 200 ms (rule 2).
	if (!join_with_timeout(reader, reader_done, 200)) {
		slots.release(); // still used by the reader: kept until the process ends
		slot_count = 0;
		phase = PHASE_IDLE;
		return false;
	}
	if (slots && device != VK_NULL_HANDLE && vk.DeviceWaitIdle != nullptr) {
		RenderingServer *rs = RenderingServer::get_singleton();
		if (rs != nullptr && rs->is_on_render_thread()) {
			_release_rd_resources();
		}
		// Bounded wait for the last frames in flight (Godot does the same right
		// after, in RenderingDevice::finalize), then release our images.
		vk.DeviceWaitIdle(device);
		_destroy_vk_objects();
	}
	phase = PHASE_IDLE;
	return true;
}

Dictionary VulkanCapture::get_stats() const {
	Dictionary d;
	d["phase"] = int(phase);
	d["failed"] = failed;
	d["failure_reason"] = failure_reason;
	d["width"] = width;
	d["height"] = height;
	d["source_width"] = source_width;
	d["source_height"] = source_height;
	d["slots"] = slot_count;
	d["latency_frames"] = int64_t(latency_frames);
	d["memory_coherent"] = memory_coherent;
	d["memory_cached"] = memory_cached;
	d["builder_usec"] = builder_usec.load();
	d["captures"] = int64_t(captures.load());
	d["dropped"] = int64_t(dropped.load());
	d["frames_read"] = int64_t(frames_read.load());
	d["frame_mean_usec"] = frame_handler.mean_usec();
	d["frame_p95_usec"] = frame_handler.percentile_usec(0.95);
	d["frame_max_usec"] = frame_handler.max_usec();
	d["frames"] = int64_t(frame_handler.count());
	d["capture_mean_usec"] = capture_handler.mean_usec();
	d["capture_p95_usec"] = capture_handler.percentile_usec(0.95);
	d["capture_max_usec"] = capture_handler.max_usec();
	d["startup_frames"] = int64_t(startup_handler.count());
	d["startup_max_usec"] = startup_handler.max_usec();
	d["sink_mean_usec"] = sink_time.mean_usec();
	d["sink_p95_usec"] = sink_time.percentile_usec(0.95);
	return d;
}

bool VulkanCapture::get_last_frame(PackedByteArray &r_nv12, int &r_width, int &r_height) const {
	std::lock_guard<std::mutex> lock(last_frame_mutex);
	if (last_frame.empty()) {
		return false;
	}
	r_nv12.resize(int64_t(last_frame.size()));
	std::memcpy(r_nv12.ptrw(), last_frame.data(), last_frame.size());
	r_width = width;
	r_height = height;
	return true;
}

} // namespace playtrail
