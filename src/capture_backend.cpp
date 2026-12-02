#include "capture_backend.h"

#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/window.hpp>

using namespace godot;

namespace playtrail {

bool CaptureOnlyBackend::is_available(String &r_reason) {
	return VulkanCapture::check_supported(r_reason);
}

bool CaptureOnlyBackend::start(const RecorderSettings &p_settings, String &r_reason) {
	SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
	if (tree == nullptr || tree->get_root() == nullptr) {
		r_reason = "no scene tree";
		return false;
	}
	VulkanCapture::Settings settings;
	settings.height = p_settings.height;
	settings.fps = p_settings.fps;
	sink_frames = 0;
	capture.start(
			settings, tree->get_root()->get_viewport_rid(),
			[this](const uint8_t *p_data, size_t p_row_pitch, int p_width, int p_height, int64_t) {
				// Stand-in for the encoder: touch the frame like an encoder would.
				uint64_t sum = 0;
				for (int y = 0; y < p_height * 3 / 2; y += 16) {
					const uint8_t *row = p_data + size_t(y) * p_row_pitch;
					for (int x = 0; x < p_width; x += 16) {
						sum += row[x];
					}
				}
				sink_checksum = sum;
				sink_frames.fetch_add(1);
			},
			[this](const String &p_reason) { report_error(p_reason); });
	r_reason = "";
	return true;
}

void CaptureOnlyBackend::stop() {
	capture.stop();
}

bool CaptureOnlyBackend::write_clip(double, const Ref<FileAccess> &, ClipMetadata &, String &r_reason, const std::atomic<bool> &) {
	r_reason = "no H.264 encoder in this version of the module";
	return false;
}

void CaptureOnlyBackend::on_render_frame() {
	capture.on_render_frame();
}

bool CaptureOnlyBackend::shutdown() {
	return capture.shutdown();
}

Dictionary CaptureOnlyBackend::get_debug_stats() const {
	Dictionary d = capture.get_stats();
	d["sink_frames"] = int64_t(sink_frames.load());
	return d;
}

} // namespace playtrail
