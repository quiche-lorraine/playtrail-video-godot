#include "gl_capture.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#include <godot_cpp/classes/rendering_server.hpp>

#include "thread_util.h"

using namespace godot;

namespace playtrail {

namespace {

int64_t now_usec() {
	return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

int64_t now_nsec() {
	return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Rect {
	int x = 0;
	int y = 0;
	int w = 0;
	int h = 0;
};

// The source keeps its aspect inside the fixed output (black bars if needed),
// with even offsets so that the 2x2 chroma blocks stay aligned.
Rect content_rect(int p_out_w, int p_out_h, int p_src_w, int p_src_h) {
	const double scale = std::min(double(p_out_w) / std::max(1, p_src_w), double(p_out_h) / std::max(1, p_src_h));
	Rect r;
	r.w = std::max(2, int(p_src_w * scale + 0.5));
	r.h = std::max(2, int(p_src_h * scale + 0.5));
	r.x = ((p_out_w - r.w) / 4) * 2;
	r.y = ((p_out_h - r.h) / 4) * 2;
	return r;
}

} // namespace

GlCapture::~GlCapture() {
	shutdown();
}

bool GlCapture::check_supported(String &r_reason) {
	RenderingServer *rs = RenderingServer::get_singleton();
	if (rs == nullptr) {
		r_reason = "no RenderingServer";
		return false;
	}
	const String driver = rs->get_current_rendering_driver_name();
	if (driver != "opengl3") {
		r_reason = "rendering driver '" + driver + "' is not supported by the OpenGL capture";
		return false;
	}
	r_reason = "";
	return true;
}

void GlCapture::start(const VulkanCapture::Settings &p_settings, RID p_viewport, FrameSink p_sink, FailureCallback p_on_failure) {
	std::lock_guard<std::mutex> lock(request_mutex);
	settings = p_settings;
	viewport = p_viewport;
	sink = std::move(p_sink);
	on_failure = std::move(p_on_failure);
	frame_handler.reset();
	capture_handler.reset();
	convert_time.reset();
	captures = 0;
	dropped = 0;
	frames_read = 0;
	rate_divisor = 1;
	wanted = true;
}

void GlCapture::_fail(const String &p_reason) {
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

void GlCapture::_save(SavedState &r_state) {
	gl.GetIntegerv(gl::READ_FRAMEBUFFER_BINDING, &r_state.read_fb);
	gl.GetIntegerv(gl::DRAW_FRAMEBUFFER_BINDING, &r_state.draw_fb);
	gl.GetIntegerv(gl::PIXEL_PACK_BUFFER_BINDING, &r_state.pack_buffer);
	gl.GetIntegerv(gl::PACK_ALIGNMENT, &r_state.pack_alignment);
	gl.GetIntegerv(gl::TEXTURE_BINDING_2D, &r_state.texture_2d);
	gl.GetIntegerv(gl::RENDERBUFFER_BINDING, &r_state.renderbuffer);
	r_state.scissor = gl.IsEnabled(gl::SCISSOR_TEST) != 0;
}

void GlCapture::_restore(const SavedState &p_state) {
	gl.BindFramebuffer(gl::READ_FRAMEBUFFER, GLuint(p_state.read_fb));
	gl.BindFramebuffer(gl::DRAW_FRAMEBUFFER, GLuint(p_state.draw_fb));
	gl.BindBuffer(gl::PIXEL_PACK_BUFFER, GLuint(p_state.pack_buffer));
	gl.PixelStorei(gl::PACK_ALIGNMENT, p_state.pack_alignment);
	gl.BindTexture(gl::TEXTURE_2D, GLuint(p_state.texture_2d));
	gl.BindRenderbuffer(gl::RENDERBUFFER, GLuint(p_state.renderbuffer));
	if (p_state.scissor) {
		gl.Enable(gl::SCISSOR_TEST);
	}
}

bool GlCapture::_initialize() {
	if (!gl_loaded) {
		gl_loaded = gl.load();
		if (!gl_loaded) {
			_fail("OpenGL entry points not found");
			return false;
		}
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	VulkanCapture::Settings s;
	RID vp;
	{
		std::lock_guard<std::mutex> lock(request_mutex);
		s = settings;
		vp = viewport;
	}
	const GLuint source = GLuint(rs->texture_get_native_handle(rs->viewport_get_texture(vp)));
	if (source == 0) {
		_fail("viewport texture not found");
		return false;
	}
	SavedState saved;
	_save(saved);
	gl.BindTexture(gl::TEXTURE_2D, source);
	gl.GetTexLevelParameteriv(gl::TEXTURE_2D, 0, gl::TEXTURE_WIDTH, &source_width);
	gl.GetTexLevelParameteriv(gl::TEXTURE_2D, 0, gl::TEXTURE_HEIGHT, &source_height);

	height = std::min(s.height, source_height) & ~1;
	width = int(double(height) * source_width / std::max(1, source_height) + 0.5) & ~1;
	bool ok = width >= 16 && height >= 16;

	if (ok) {
		gl.GenFramebuffers(1, &read_fbo);
		gl.GenFramebuffers(1, &draw_fbo);
		gl.GenRenderbuffers(1, &color_rb);
		gl.BindRenderbuffer(gl::RENDERBUFFER, color_rb);
		gl.RenderbufferStorage(gl::RENDERBUFFER, gl::RGBA8, width, height);
		gl.BindFramebuffer(gl::DRAW_FRAMEBUFFER, draw_fbo);
		gl.FramebufferRenderbuffer(gl::DRAW_FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::RENDERBUFFER, color_rb);
		ok = gl.CheckFramebufferStatus(gl::DRAW_FRAMEBUFFER) == gl::FRAMEBUFFER_COMPLETE;
	}
	if (ok) {
		slot_count = std::max(2, s.slots);
		slots.reset(new Slot[slot_count]);
		for (int i = 0; i < slot_count; i++) {
			gl.GenBuffers(1, &slots[i].pbo);
			gl.BindBuffer(gl::PIXEL_PACK_BUFFER, slots[i].pbo);
			gl.BufferData(gl::PIXEL_PACK_BUFFER, GLsizeiptr(width) * height * 4, nullptr, gl::STREAM_READ);
		}
		ok = gl.GetError() == gl::NO_ERROR;
	}
	_restore(saved);
	if (!ok) {
		_fail("OpenGL capture objects could not be created");
		return false;
	}

	period_usec = int64_t(1000000.0 / std::max(1.0, s.fps));
	next_capture_usec = now_usec();
	attached_texture = 0;
	reader_quit = false;
	reader_done = false;
	reader = std::thread(&GlCapture::_reader_loop, this);
	running = true;
	return true;
}

bool GlCapture::_capture(Slot &p_slot, int64_t p_now_usec) {
	RenderingServer *rs = RenderingServer::get_singleton();
	RID vp;
	{
		std::lock_guard<std::mutex> lock(request_mutex);
		vp = viewport;
	}
	const GLuint source = GLuint(rs->texture_get_native_handle(rs->viewport_get_texture(vp)));
	if (source == 0) {
		return false;
	}
	SavedState saved;
	_save(saved);
	if (saved.scissor) {
		gl.Disable(gl::SCISSOR_TEST); // the blit honours the scissor test
	}
	gl.BindFramebuffer(gl::READ_FRAMEBUFFER, read_fbo);
	if (source != attached_texture) {
		// New or resized viewport: same output size, new aspect.
		gl.FramebufferTexture2D(gl::READ_FRAMEBUFFER, gl::COLOR_ATTACHMENT0, gl::TEXTURE_2D, source, 0);
		gl.BindTexture(gl::TEXTURE_2D, source);
		gl.GetTexLevelParameteriv(gl::TEXTURE_2D, 0, gl::TEXTURE_WIDTH, &source_width);
		gl.GetTexLevelParameteriv(gl::TEXTURE_2D, 0, gl::TEXTURE_HEIGHT, &source_height);
		attached_texture = source;
	}
	const Rect r = content_rect(width, height, source_width, source_height);
	gl.BindFramebuffer(gl::DRAW_FRAMEBUFFER, draw_fbo);
	// Godot's Compatibility renderer stores viewport textures top row first, so
	// a straight blit makes glReadPixels return the picture top row first
	// (checked against Godot's own screenshot, tools/v11/gl_clip.gd).
	gl.BlitFramebuffer(0, 0, source_width, source_height, r.x, r.y, r.x + r.w, r.y + r.h, gl::COLOR_BUFFER_BIT, gl::LINEAR);
	gl.BindFramebuffer(gl::READ_FRAMEBUFFER, draw_fbo);
	gl.BindBuffer(gl::PIXEL_PACK_BUFFER, p_slot.pbo);
	gl.PixelStorei(gl::PACK_ALIGNMENT, 4);
	gl.ReadPixels(0, 0, width, height, gl::RGBA, gl::UNSIGNED_BYTE, nullptr); // into the buffer: asynchronous
	p_slot.fence = gl.FenceSync(gl::SYNC_GPU_COMMANDS_COMPLETE, 0);
	p_slot.capture_usec = p_now_usec;
	_restore(saved);
	return p_slot.fence != nullptr;
}

void GlCapture::on_render_frame() {
	const int64_t t0 = now_nsec();
	bool timed = false;
	bool captured = false;

	if (!running) {
		if (wanted.load() && !failed) {
			timed = true;
			_initialize();
		}
	} else if (!wanted.load()) {
		// Stop: the reader must be done with every mapped buffer first.
		reader_quit = true;
		if (reader_done.load()) {
			if (reader.joinable()) {
				reader.join(); // already returned: no wait
			}
			_release();
		}
	} else {
		timed = true;
		SavedState saved;
		bool state_saved = false;
		for (int i = 0; i < slot_count; i++) {
			Slot &slot = slots[i];
			const int state = slot.state.load(std::memory_order_acquire);
			if (state == SLOT_GPU && gl.ClientWaitSync(slot.fence, 0, 0) != 0x911D /* TIMEOUT_EXPIRED */) {
				if (!state_saved) {
					_save(saved);
					state_saved = true;
				}
				gl.DeleteSync(slot.fence);
				slot.fence = nullptr;
				gl.BindBuffer(gl::PIXEL_PACK_BUFFER, slot.pbo);
				slot.mapped = static_cast<const uint8_t *>(gl.MapBufferRange(gl::PIXEL_PACK_BUFFER, 0, GLsizeiptr(width) * height * 4, gl::MAP_READ_BIT));
				slot.state.store(slot.mapped ? SLOT_READY : SLOT_FREE, std::memory_order_release);
			} else if (state == SLOT_DONE) {
				if (!state_saved) {
					_save(saved);
					state_saved = true;
				}
				gl.BindBuffer(gl::PIXEL_PACK_BUFFER, slot.pbo);
				gl.UnmapBuffer(gl::PIXEL_PACK_BUFFER);
				slot.mapped = nullptr;
				slot.state.store(SLOT_FREE, std::memory_order_release);
			}
		}
		if (state_saved) {
			_restore(saved);
		}

		const int64_t now = now_usec();
		if (!paused.load() && now >= next_capture_usec) {
			const int64_t period = period_usec * rate_divisor.load();
			next_capture_usec += period;
			if (next_capture_usec < now) {
				next_capture_usec = now + period;
			}
			Slot *free_slot = nullptr;
			for (int i = 0; i < slot_count && free_slot == nullptr; i++) {
				if (slots[i].state.load(std::memory_order_acquire) == SLOT_FREE) {
					free_slot = &slots[i];
				}
			}
			if (free_slot == nullptr) {
				dropped.fetch_add(1);
			} else if (_capture(*free_slot, now)) {
				free_slot->state.store(SLOT_GPU, std::memory_order_release);
				captures.fetch_add(1);
				captured = true;
			} else {
				_fail("OpenGL capture failed");
			}
		}
	}

	if (timed) {
		const int64_t elapsed = now_nsec() - t0;
		cost_sum_nsec.fetch_add(elapsed);
		cost_frames.fetch_add(1);
		frame_handler.add(elapsed);
		if (captured) {
			capture_handler.add(elapsed);
		}
	}
}

void GlCapture::_reader_loop() {
	FrameSink frame_sink;
	{
		std::lock_guard<std::mutex> lock(request_mutex);
		frame_sink = sink;
	}
	std::vector<uint8_t> nv12(size_t(width) * size_t(height) * 3 / 2);
	while (!reader_quit.load()) {
		bool did_work = false;
		for (int i = 0; i < slot_count; i++) {
			Slot &slot = slots[i];
			int expected = SLOT_READY;
			if (!slot.state.compare_exchange_strong(expected, SLOT_READING, std::memory_order_acq_rel)) {
				continue;
			}
			const int64_t t0 = now_nsec();
			// RGBA to NV12, BT.709 limited range, integer maths. Outside the
			// content rectangle (letterbox), black.
			const Rect r = content_rect(width, height, source_width, source_height);
			const uint8_t *rgba = slot.mapped;
			uint8_t *luma = nv12.data();
			uint8_t *chroma = nv12.data() + size_t(width) * size_t(height);
			for (int y = 0; y < height; y += 2) {
				for (int x = 0; x < width; x += 2) {
					int cb = 0;
					int cr = 0;
					for (int dy = 0; dy < 2; dy++) {
						for (int dx = 0; dx < 2; dx++) {
							const int px = x + dx;
							const int py = y + dy;
							int R = 0, G = 0, B = 0;
							if (px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h) {
								const uint8_t *p = rgba + (size_t(py) * size_t(width) + size_t(px)) * 4;
								R = p[0];
								G = p[1];
								B = p[2];
							}
							luma[size_t(py) * size_t(width) + size_t(px)] = uint8_t((47 * R + 157 * G + 16 * B + 4096 + 128) >> 8);
							cb += -26 * R - 87 * G + 112 * B;
							cr += 112 * R - 102 * G - 10 * B;
						}
					}
					uint8_t *uv = chroma + size_t(y / 2) * size_t(width) + size_t(x);
					uv[0] = uint8_t(std::clamp((cb / 4 + 32768 + 128) >> 8, 0, 255));
					uv[1] = uint8_t(std::clamp((cr / 4 + 32768 + 128) >> 8, 0, 255));
				}
			}
			if (frame_sink) {
				frame_sink(nv12.data(), size_t(width), width, height, slot.capture_usec);
			}
			convert_time.add(now_nsec() - t0);
			slot.state.store(SLOT_DONE, std::memory_order_release); // unmapped by the render thread
			frames_read.fetch_add(1);
			did_work = true;
		}
		if (!did_work) {
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	}
	reader_done = true;
}

void GlCapture::_release() {
	if (gl_loaded) {
		SavedState saved;
		_save(saved);
		for (int i = 0; i < slot_count && slots; i++) {
			Slot &slot = slots[i];
			if (slot.fence != nullptr) {
				gl.DeleteSync(slot.fence);
				slot.fence = nullptr;
			}
			if (slot.mapped != nullptr) {
				gl.BindBuffer(gl::PIXEL_PACK_BUFFER, slot.pbo);
				gl.UnmapBuffer(gl::PIXEL_PACK_BUFFER);
				slot.mapped = nullptr;
			}
			gl.DeleteBuffers(1, &slot.pbo);
		}
		gl.DeleteFramebuffers(1, &read_fbo);
		gl.DeleteFramebuffers(1, &draw_fbo);
		gl.DeleteRenderbuffers(1, &color_rb);
		_restore(saved);
	}
	read_fbo = draw_fbo = color_rb = 0;
	slots.reset();
	slot_count = 0;
	running = false;
}

bool GlCapture::shutdown() {
	wanted = false;
	reader_quit = true;
	if (!join_with_timeout(reader, reader_done, 200)) {
		slots.release(); // still read by the reader: kept until the process ends
		slot_count = 0;
		running = false;
		return false;
	}
	RenderingServer *rs = RenderingServer::get_singleton();
	if (running && rs != nullptr && rs->is_on_render_thread()) {
		_release(); // the GL context is still current at extension shutdown
	}
	running = false;
	return true;
}

Dictionary GlCapture::get_stats() const {
	Dictionary d;
	d["failed"] = failed;
	d["failure_reason"] = failure_reason;
	d["width"] = width;
	d["height"] = height;
	d["source_width"] = source_width;
	d["source_height"] = source_height;
	d["slots"] = slot_count;
	d["captures"] = int64_t(captures.load());
	d["dropped"] = int64_t(dropped.load());
	d["frames_read"] = int64_t(frames_read.load());
	d["frames"] = int64_t(frame_handler.count());
	d["frame_mean_usec"] = frame_handler.mean_usec();
	d["frame_p95_usec"] = frame_handler.percentile_usec(0.95);
	d["frame_max_usec"] = frame_handler.max_usec();
	d["capture_mean_usec"] = capture_handler.mean_usec();
	d["capture_p95_usec"] = capture_handler.percentile_usec(0.95);
	d["capture_max_usec"] = capture_handler.max_usec();
	d["convert_mean_usec"] = convert_time.mean_usec();
	return d;
}

} // namespace playtrail
