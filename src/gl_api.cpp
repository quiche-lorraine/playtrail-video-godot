#include "gl_api.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace playtrail {

namespace {

using ProcLoader = void *(*)(const char *);

#ifdef _WIN32
HMODULE opengl32 = nullptr;
using WglGetProcAddress = PROC(WINAPI *)(LPCSTR);
WglGetProcAddress wgl_get_proc_address = nullptr;

void *load_proc(const char *p_name) {
	void *p = wgl_get_proc_address ? reinterpret_cast<void *>(wgl_get_proc_address(p_name)) : nullptr;
	// wglGetProcAddress returns small values instead of NULL on some drivers,
	// and nothing for OpenGL 1.1 functions: those come from opengl32.dll.
	const intptr_t v = reinterpret_cast<intptr_t>(p);
	if (v == 0 || v == 1 || v == 2 || v == 3 || v == -1) {
		p = opengl32 ? reinterpret_cast<void *>(GetProcAddress(opengl32, p_name)) : nullptr;
	}
	return p;
}

bool init_loader() {
	opengl32 = GetModuleHandleW(L"opengl32.dll");
	if (opengl32 == nullptr) {
		return false;
	}
	wgl_get_proc_address = reinterpret_cast<WglGetProcAddress>(reinterpret_cast<void *>(GetProcAddress(opengl32, "wglGetProcAddress")));
	return wgl_get_proc_address != nullptr;
}
#else
using GetProc = void *(*)(const char *);
GetProc egl_get_proc_address = nullptr;
GetProc glx_get_proc_address = nullptr;
void *gl_library = nullptr;

void *load_proc(const char *p_name) {
	void *p = nullptr;
	if (glx_get_proc_address != nullptr) {
		p = glx_get_proc_address(p_name);
	}
	if (p == nullptr && egl_get_proc_address != nullptr) {
		p = egl_get_proc_address(p_name);
	}
	if (p == nullptr && gl_library != nullptr) {
		p = dlsym(gl_library, p_name);
	}
	return p;
}

bool init_loader() {
	// Use whatever Godot loaded: GLX on X11, EGL on Wayland.
	if (void *glx = dlopen("libGL.so.1", RTLD_NOW | RTLD_NOLOAD)) {
		gl_library = glx;
		glx_get_proc_address = reinterpret_cast<GetProc>(dlsym(glx, "glXGetProcAddressARB"));
	}
	if (void *egl = dlopen("libEGL.so.1", RTLD_NOW | RTLD_NOLOAD)) {
		egl_get_proc_address = reinterpret_cast<GetProc>(dlsym(egl, "eglGetProcAddress"));
	}
	if (gl_library == nullptr) {
		gl_library = dlopen("libOpenGL.so.0", RTLD_NOW | RTLD_NOLOAD);
	}
	return glx_get_proc_address != nullptr || egl_get_proc_address != nullptr || gl_library != nullptr;
}
#endif

template <typename T>
bool load_one(T &r_function, const char *p_name) {
	r_function = reinterpret_cast<T>(load_proc(p_name));
	return r_function != nullptr;
}

} // namespace

bool GlApi::load() {
	if (!init_loader()) {
		return false;
	}
	return load_one(GetIntegerv, "glGetIntegerv") && load_one(GetString, "glGetString") && load_one(GetError, "glGetError") && load_one(IsEnabled, "glIsEnabled") &&
			load_one(Enable, "glEnable") && load_one(Disable, "glDisable") && load_one(BindTexture, "glBindTexture") &&
			load_one(GetTexLevelParameteriv, "glGetTexLevelParameteriv") && load_one(GenFramebuffers, "glGenFramebuffers") &&
			load_one(DeleteFramebuffers, "glDeleteFramebuffers") && load_one(BindFramebuffer, "glBindFramebuffer") &&
			load_one(FramebufferTexture2D, "glFramebufferTexture2D") && load_one(FramebufferRenderbuffer, "glFramebufferRenderbuffer") &&
			load_one(CheckFramebufferStatus, "glCheckFramebufferStatus") && load_one(GenRenderbuffers, "glGenRenderbuffers") &&
			load_one(DeleteRenderbuffers, "glDeleteRenderbuffers") && load_one(BindRenderbuffer, "glBindRenderbuffer") &&
			load_one(RenderbufferStorage, "glRenderbufferStorage") && load_one(BlitFramebuffer, "glBlitFramebuffer") &&
			load_one(ClearColor, "glClearColor") && load_one(Clear, "glClear") && load_one(GenBuffers, "glGenBuffers") &&
			load_one(DeleteBuffers, "glDeleteBuffers") && load_one(BindBuffer, "glBindBuffer") && load_one(BufferData, "glBufferData") &&
			load_one(PixelStorei, "glPixelStorei") && load_one(ReadPixels, "glReadPixels") && load_one(FenceSync, "glFenceSync") &&
			load_one(ClientWaitSync, "glClientWaitSync") && load_one(DeleteSync, "glDeleteSync") &&
			load_one(MapBufferRange, "glMapBufferRange") && load_one(UnmapBuffer, "glUnmapBuffer");
}

} // namespace playtrail
