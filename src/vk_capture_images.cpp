// Capture images on Vulkan: linear tiling, host-visible memory, mapped once.

#include "capture_images.h"
#include "vk_api.h"

#include <vector>

using namespace godot;

namespace playtrail {

namespace {

class VulkanCaptureImages : public CaptureImages {
public:
	~VulkanCaptureImages() override { destroy(); }

	bool init(RenderingDevice *p_rd, String &r_error) override {
		instance = reinterpret_cast<VkInstance>(p_rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_TOPMOST_OBJECT, RID(), 0));
		physical = reinterpret_cast<VkPhysicalDevice>(p_rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_PHYSICAL_DEVICE, RID(), 0));
		device = reinterpret_cast<VkDevice>(p_rd->get_driver_resource(RenderingDevice::DRIVER_RESOURCE_LOGICAL_DEVICE, RID(), 0));
		if (instance == VK_NULL_HANDLE || physical == VK_NULL_HANDLE || device == VK_NULL_HANDLE) {
			r_error = "Vulkan handles not available";
			return false;
		}
		return true;
	}

	bool create(int p_count, int p_width, int p_height, String &r_error) override {
		if (!vk.load(instance, device)) {
			r_error = "Vulkan entry points not found";
			return false;
		}
		VkFormatProperties format_properties = {};
		vk.GetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R8_UNORM, &format_properties);
		if (!(format_properties.linearTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)) {
			r_error = "linear storage images are not supported by this GPU";
			return false;
		}
		VkImageFormatProperties image_properties = {};
		if (vk.GetPhysicalDeviceImageFormatProperties(physical, VK_FORMAT_R8_UNORM, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_LINEAR,
					VK_IMAGE_USAGE_STORAGE_BIT, 0, &image_properties) != VK_SUCCESS ||
				image_properties.maxExtent.width < uint32_t(p_width) || image_properties.maxExtent.height < uint32_t(p_height)) {
			r_error = "linear storage image of this size not supported";
			return false;
		}
		VkPhysicalDeviceMemoryProperties memory_properties = {};
		vk.GetPhysicalDeviceMemoryProperties(physical, &memory_properties);

		images.resize(size_t(p_count));
		for (Image &img : images) {
			VkImageCreateInfo image_info = {};
			image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
			image_info.imageType = VK_IMAGE_TYPE_2D;
			image_info.format = VK_FORMAT_R8_UNORM;
			image_info.extent = { uint32_t(p_width), uint32_t(p_height), 1 };
			image_info.mipLevels = 1;
			image_info.arrayLayers = 1;
			image_info.samples = VK_SAMPLE_COUNT_1_BIT;
			image_info.tiling = VK_IMAGE_TILING_LINEAR;
			image_info.usage = VK_IMAGE_USAGE_STORAGE_BIT;
			image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
			image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
			if (vk.CreateImage(device, &image_info, nullptr, &img.image) != VK_SUCCESS) {
				r_error = "vkCreateImage failed";
				return false;
			}
			VkMemoryRequirements requirements = {};
			vk.GetImageMemoryRequirements(device, img.image, &requirements);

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
				r_error = "no host-visible memory for the capture images";
				return false;
			}
			memory_coherent = type_flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
			memory_cached = type_flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT;

			VkMemoryAllocateInfo allocate_info = {};
			allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
			allocate_info.allocationSize = requirements.size;
			allocate_info.memoryTypeIndex = uint32_t(type_index);
			if (vk.AllocateMemory(device, &allocate_info, nullptr, &img.memory) != VK_SUCCESS ||
					vk.BindImageMemory(device, img.image, img.memory, 0) != VK_SUCCESS) {
				r_error = "capture image memory allocation failed";
				return false;
			}
			void *mapped = nullptr;
			if (vk.MapMemory(device, img.memory, 0, VK_WHOLE_SIZE, 0, &mapped) != VK_SUCCESS) {
				r_error = "vkMapMemory failed";
				return false;
			}
			img.mapped = static_cast<uint8_t *>(mapped);
			VkImageSubresource subresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0 };
			VkSubresourceLayout layout = {};
			vk.GetImageSubresourceLayout(device, img.image, &subresource, &layout);
			img.offset = layout.offset;
			img.row_pitch = layout.rowPitch;
		}
		return true;
	}

	uint64_t native_handle(int p_index) const override {
		return uint64_t(reinterpret_cast<uintptr_t>(images[size_t(p_index)].image));
	}

	const uint8_t *read(int p_index, size_t &r_row_pitch) override {
		Image &img = images[size_t(p_index)];
		if (!memory_coherent) {
			VkMappedMemoryRange range = {};
			range.sType = VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE;
			range.memory = img.memory;
			range.offset = 0;
			range.size = VK_WHOLE_SIZE;
			vk.InvalidateMappedMemoryRanges(device, 1, &range);
		}
		r_row_pitch = size_t(img.row_pitch);
		return img.mapped + img.offset;
	}

	bool wait_idle() override {
		// Godot does the same right after, in RenderingDevice::finalize.
		if (vk.DeviceWaitIdle != nullptr && device != VK_NULL_HANDLE) {
			vk.DeviceWaitIdle(device);
		}
		return true;
	}

	void destroy() override {
		for (Image &img : images) {
			if (img.mapped != nullptr) {
				vk.UnmapMemory(device, img.memory);
				img.mapped = nullptr;
			}
			if (img.image != VK_NULL_HANDLE) {
				vk.DestroyImage(device, img.image, nullptr);
				img.image = VK_NULL_HANDLE;
			}
			if (img.memory != VK_NULL_HANDLE) {
				vk.FreeMemory(device, img.memory, nullptr);
				img.memory = VK_NULL_HANDLE;
			}
		}
		images.clear();
	}

	void add_stats(Dictionary &r_stats) const override {
		r_stats["memory_coherent"] = memory_coherent;
		r_stats["memory_cached"] = memory_cached;
	}

private:
	struct Image {
		VkImage image = VK_NULL_HANDLE;
		VkDeviceMemory memory = VK_NULL_HANDLE;
		uint8_t *mapped = nullptr;
		VkDeviceSize offset = 0;
		VkDeviceSize row_pitch = 0;
	};

	VkApi vk;
	VkInstance instance = VK_NULL_HANDLE;
	VkPhysicalDevice physical = VK_NULL_HANDLE;
	VkDevice device = VK_NULL_HANDLE;
	std::vector<Image> images;
	bool memory_coherent = false;
	bool memory_cached = false;
};

} // namespace

std::unique_ptr<CaptureImages> make_vulkan_capture_images() {
	return std::make_unique<VulkanCaptureImages>();
}

} // namespace playtrail
