#pragma once

// The few OpenGL 3.3 entry points and constants the Compatibility capture
// needs, loaded at runtime from the context Godot made current. The values
// are those of the OpenGL specification; no GL header or library is linked.

#include <cstddef>
#include <cstdint>

namespace playtrail {

using GLenum = unsigned int;
using GLuint = unsigned int;
using GLint = int;
using GLsizei = int;
using GLbitfield = unsigned int;
using GLboolean = unsigned char;
using GLsizeiptr = std::ptrdiff_t;
using GLintptr = std::ptrdiff_t;
using GLuint64 = uint64_t;
using GLsync = struct __GLsync *;

namespace gl {
constexpr GLenum TEXTURE_2D = 0x0DE1;
constexpr GLenum TEXTURE_BINDING_2D = 0x8069;
constexpr GLenum TEXTURE_WIDTH = 0x1000;
constexpr GLenum TEXTURE_HEIGHT = 0x1001;
constexpr GLenum RGBA = 0x1908;
constexpr GLenum RGBA8 = 0x8058;
constexpr GLenum UNSIGNED_BYTE = 0x1401;
constexpr GLenum READ_FRAMEBUFFER = 0x8CA8;
constexpr GLenum DRAW_FRAMEBUFFER = 0x8CA9;
constexpr GLenum READ_FRAMEBUFFER_BINDING = 0x8CAA;
constexpr GLenum DRAW_FRAMEBUFFER_BINDING = 0x8CA6;
constexpr GLenum RENDERBUFFER = 0x8D41;
constexpr GLenum RENDERBUFFER_BINDING = 0x8CA7;
constexpr GLenum COLOR_ATTACHMENT0 = 0x8CE0;
constexpr GLenum FRAMEBUFFER_COMPLETE = 0x8CD5;
constexpr GLenum PIXEL_PACK_BUFFER = 0x88EB;
constexpr GLenum PIXEL_PACK_BUFFER_BINDING = 0x88ED;
constexpr GLenum STREAM_READ = 0x88E1;
constexpr GLenum PACK_ALIGNMENT = 0x0D05;
constexpr GLenum SCISSOR_TEST = 0x0C11;
constexpr GLenum COLOR_BUFFER_BIT = 0x00004000;
constexpr GLenum LINEAR = 0x2601;
constexpr GLenum MAP_READ_BIT = 0x0001;
constexpr GLenum SYNC_GPU_COMMANDS_COMPLETE = 0x9117;
constexpr GLenum ALREADY_SIGNALED = 0x911A;
constexpr GLenum CONDITION_SATISFIED = 0x911C;
constexpr GLenum NO_ERROR = 0;
constexpr GLenum VERSION = 0x1F02;
} // namespace gl

struct GlApi {
	void (*GetIntegerv)(GLenum, GLint *) = nullptr;
	const unsigned char *(*GetString)(GLenum) = nullptr;
	GLenum (*GetError)() = nullptr;
	GLboolean (*IsEnabled)(GLenum) = nullptr;
	void (*Enable)(GLenum) = nullptr;
	void (*Disable)(GLenum) = nullptr;
	void (*BindTexture)(GLenum, GLuint) = nullptr;
	void (*GetTexLevelParameteriv)(GLenum, GLint, GLenum, GLint *) = nullptr;
	void (*GenFramebuffers)(GLsizei, GLuint *) = nullptr;
	void (*DeleteFramebuffers)(GLsizei, const GLuint *) = nullptr;
	void (*BindFramebuffer)(GLenum, GLuint) = nullptr;
	void (*FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint) = nullptr;
	void (*FramebufferRenderbuffer)(GLenum, GLenum, GLenum, GLuint) = nullptr;
	GLenum (*CheckFramebufferStatus)(GLenum) = nullptr;
	void (*GenRenderbuffers)(GLsizei, GLuint *) = nullptr;
	void (*DeleteRenderbuffers)(GLsizei, const GLuint *) = nullptr;
	void (*BindRenderbuffer)(GLenum, GLuint) = nullptr;
	void (*RenderbufferStorage)(GLenum, GLenum, GLsizei, GLsizei) = nullptr;
	void (*BlitFramebuffer)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum) = nullptr;
	void (*ClearColor)(float, float, float, float) = nullptr;
	void (*Clear)(GLbitfield) = nullptr;
	void (*GenBuffers)(GLsizei, GLuint *) = nullptr;
	void (*DeleteBuffers)(GLsizei, const GLuint *) = nullptr;
	void (*BindBuffer)(GLenum, GLuint) = nullptr;
	void (*BufferData)(GLenum, GLsizeiptr, const void *, GLenum) = nullptr;
	void (*PixelStorei)(GLenum, GLint) = nullptr;
	void (*ReadPixels)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *) = nullptr;
	GLsync (*FenceSync)(GLenum, GLbitfield) = nullptr;
	GLenum (*ClientWaitSync)(GLsync, GLbitfield, GLuint64) = nullptr;
	void (*DeleteSync)(GLsync) = nullptr;
	void *(*MapBufferRange)(GLenum, GLintptr, GLsizeiptr, GLbitfield) = nullptr;
	GLboolean (*UnmapBuffer)(GLenum) = nullptr;

	// Loads every entry point from the current context. Render thread only.
	bool load();
};

} // namespace playtrail
