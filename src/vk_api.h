#pragma once

// Minimal Vulkan function table, loaded at runtime from the Vulkan loader that
// Godot already uses. The extension never links against Vulkan: on a machine
// or a renderer without Vulkan, nothing is loaded and capture is unavailable.

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

namespace playtrail {

struct VkApi {
	PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
	PFN_vkGetDeviceProcAddr GetDeviceProcAddr = nullptr;
	// Instance level.
	PFN_vkGetPhysicalDeviceFormatProperties GetPhysicalDeviceFormatProperties = nullptr;
	PFN_vkGetPhysicalDeviceImageFormatProperties GetPhysicalDeviceImageFormatProperties = nullptr;
	PFN_vkGetPhysicalDeviceMemoryProperties GetPhysicalDeviceMemoryProperties = nullptr;
	PFN_vkGetPhysicalDeviceProperties GetPhysicalDeviceProperties = nullptr;
	// Device level.
	PFN_vkCreateImage CreateImage = nullptr;
	PFN_vkDestroyImage DestroyImage = nullptr;
	PFN_vkGetImageMemoryRequirements GetImageMemoryRequirements = nullptr;
	PFN_vkGetImageSubresourceLayout GetImageSubresourceLayout = nullptr;
	PFN_vkAllocateMemory AllocateMemory = nullptr;
	PFN_vkFreeMemory FreeMemory = nullptr;
	PFN_vkBindImageMemory BindImageMemory = nullptr;
	PFN_vkMapMemory MapMemory = nullptr;
	PFN_vkUnmapMemory UnmapMemory = nullptr;
	PFN_vkInvalidateMappedMemoryRanges InvalidateMappedMemoryRanges = nullptr;
	PFN_vkDeviceWaitIdle DeviceWaitIdle = nullptr;

	// Loads every function for this instance and device. Returns false (and
	// leaves the table unusable) if the loader or a function is missing.
	bool load(VkInstance p_instance, VkDevice p_device);
};

} // namespace playtrail
