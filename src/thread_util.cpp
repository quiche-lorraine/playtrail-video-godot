#include "thread_util.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace playtrail {

void pin_library() {
#ifdef _WIN32
	HMODULE module = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
			reinterpret_cast<LPCWSTR>(reinterpret_cast<void *>(&pin_library)), &module);
#else
	Dl_info info;
	if (dladdr(reinterpret_cast<void *>(&pin_library), &info) != 0 && info.dli_fname != nullptr) {
		// RTLD_NODELETE on the already loaded library: dlclose() will not unload it.
		dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD | RTLD_NODELETE);
	}
#endif
}

} // namespace playtrail
