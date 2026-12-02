#include "vk_api.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace playtrail {

namespace {

PFN_vkGetInstanceProcAddr find_loader_entry_point() {
#ifdef _WIN32
	// Godot has already loaded the loader: reuse it rather than load a second copy.
	HMODULE module = GetModuleHandleW(L"vulkan-1.dll");
	if (module == nullptr) {
		return nullptr;
	}
	return reinterpret_cast<PFN_vkGetInstanceProcAddr>(reinterpret_cast<void *>(GetProcAddress(module, "vkGetInstanceProcAddr")));
#else
	void *module = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_NOLOAD);
	if (module == nullptr) {
		module = dlopen("libvulkan.so", RTLD_NOW | RTLD_NOLOAD);
	}
	if (module == nullptr) {
		return nullptr;
	}
	// The handle is intentionally kept: the loader stays loaded by Godot anyway.
	return reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(module, "vkGetInstanceProcAddr"));
#endif
}

} // namespace

bool VkApi::load(VkInstance p_instance, VkDevice p_device) {
	GetInstanceProcAddr = find_loader_entry_point();
	if (GetInstanceProcAddr == nullptr || p_instance == VK_NULL_HANDLE || p_device == VK_NULL_HANDLE) {
		return false;
	}

#define LOAD_INSTANCE(name)                                                                              \
	name = reinterpret_cast<PFN_vk##name>(GetInstanceProcAddr(p_instance, "vk" #name));                \
	if (name == nullptr) {                                                                               \
		return false;                                                                                    \
	}

	LOAD_INSTANCE(GetDeviceProcAddr)
	LOAD_INSTANCE(GetPhysicalDeviceFormatProperties)
	LOAD_INSTANCE(GetPhysicalDeviceImageFormatProperties)
	LOAD_INSTANCE(GetPhysicalDeviceMemoryProperties)
	LOAD_INSTANCE(GetPhysicalDeviceProperties)
#undef LOAD_INSTANCE

#define LOAD_DEVICE(name)                                                                                \
	name = reinterpret_cast<PFN_vk##name>(GetDeviceProcAddr(p_device, "vk" #name));                    \
	if (name == nullptr) {                                                                               \
		return false;                                                                                    \
	}

	LOAD_DEVICE(CreateImage)
	LOAD_DEVICE(DestroyImage)
	LOAD_DEVICE(GetImageMemoryRequirements)
	LOAD_DEVICE(GetImageSubresourceLayout)
	LOAD_DEVICE(AllocateMemory)
	LOAD_DEVICE(FreeMemory)
	LOAD_DEVICE(BindImageMemory)
	LOAD_DEVICE(MapMemory)
	LOAD_DEVICE(UnmapMemory)
	LOAD_DEVICE(InvalidateMappedMemoryRanges)
	LOAD_DEVICE(DeviceWaitIdle)
#undef LOAD_DEVICE

	return true;
}

} // namespace playtrail
