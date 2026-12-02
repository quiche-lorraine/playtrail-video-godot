#include "playtrail_video.h"

#include <algorithm>

#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/core/class_db.hpp>

namespace godot {

PlaytrailVideo::Status PlaytrailVideo::get_status() const {
	return STATUS_UNAVAILABLE;
}

Error PlaytrailVideo::_probe_start(double p_fps, int p_height) {
	SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
	if (tree == nullptr || tree->get_root() == nullptr) {
		return ERR_UNAVAILABLE;
	}
	if (!connected) {
		RenderingServer::get_singleton()->connect("frame_post_draw", callable_mp(this, &PlaytrailVideo::_on_frame_post_draw));
		connected = true;
	}
	playtrail::GpuCapture::Settings settings;
	settings.fps = p_fps;
	settings.height = p_height;
	return capture.start(settings, tree->get_root()->get_viewport_rid()) ? OK : ERR_UNAVAILABLE;
}

void PlaytrailVideo::_probe_stop() {
	capture.stop();
}

Dictionary PlaytrailVideo::_probe_get_stats() const {
	return capture.get_stats();
}

Ref<Image> PlaytrailVideo::_probe_get_last_frame() const {
	PackedByteArray nv12;
	int w = 0;
	int h = 0;
	if (!capture.get_last_frame(nv12, w, h)) {
		return Ref<Image>();
	}
	// Debug conversion back to RGB (BT.709, limited range), on the calling thread.
	PackedByteArray rgb;
	rgb.resize(int64_t(w) * h * 3);
	const uint8_t *src = nv12.ptr();
	uint8_t *dst = rgb.ptrw();
	auto clamp8 = [](double v) { return uint8_t(std::clamp(v, 0.0, 255.0) + 0.5); };
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const double luma = (src[y * w + x] - 16.0) * 255.0 / 219.0;
			const uint8_t *uv = src + w * h + (y / 2) * w + (x / 2) * 2;
			const double cb = (uv[0] - 128.0) * 255.0 / 224.0;
			const double cr = (uv[1] - 128.0) * 255.0 / 224.0;
			uint8_t *p = dst + (int64_t(y) * w + x) * 3;
			p[0] = clamp8(luma + 1.5748 * cr);
			p[1] = clamp8(luma - 0.1873 * cb - 0.4681 * cr);
			p[2] = clamp8(luma + 1.8556 * cb);
		}
	}
	return Image::create_from_data(w, h, false, Image::FORMAT_RGB8, rgb);
}

void PlaytrailVideo::shutdown() {
	if (connected) {
		RenderingServer *rs = RenderingServer::get_singleton();
		if (rs != nullptr) {
			rs->disconnect("frame_post_draw", callable_mp(this, &PlaytrailVideo::_on_frame_post_draw));
		}
		connected = false;
	}
	capture.shutdown();
}

void PlaytrailVideo::_on_frame_post_draw() {
	// With a separate render thread, Godot emits frame_post_draw on the main
	// thread (deferred). RenderingDevice must only be used on the render thread.
	RenderingServer *rs = RenderingServer::get_singleton();
	if (rs->is_on_render_thread()) {
		capture.on_frame_post_draw();
	} else {
		rs->call_on_render_thread(callable_mp(this, &PlaytrailVideo::_on_render_thread_step));
	}
}

void PlaytrailVideo::_on_render_thread_step() {
	capture.on_frame_post_draw();
}

void PlaytrailVideo::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_status"), &PlaytrailVideo::get_status);
	BIND_ENUM_CONSTANT(STATUS_UNAVAILABLE);

	ClassDB::bind_method(D_METHOD("_probe_start", "fps", "height"), &PlaytrailVideo::_probe_start);
	ClassDB::bind_method(D_METHOD("_probe_stop"), &PlaytrailVideo::_probe_stop);
	ClassDB::bind_method(D_METHOD("_probe_get_stats"), &PlaytrailVideo::_probe_get_stats);
	ClassDB::bind_method(D_METHOD("_probe_get_last_frame"), &PlaytrailVideo::_probe_get_last_frame);
}

} // namespace godot
