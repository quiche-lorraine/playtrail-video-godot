#pragma once

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/object.hpp>
#include <godot_cpp/core/binder_common.hpp>
#include <godot_cpp/variant/dictionary.hpp>

#include "gpu_capture.h"

namespace godot {

// Engine singleton exposed to GDScript as "PlaytrailVideo".
// The public API (start, stop, save_clip, signals) comes with ticket V3, once
// validated. The _probe_* methods are internal hooks of the V2 prototype, used
// by the measurement scene only: they are not part of the public API and will
// be removed.
class PlaytrailVideo : public Object {
	GDCLASS(PlaytrailVideo, Object)

public:
	static constexpr const char *SINGLETON_NAME = "PlaytrailVideo";

	enum Status {
		STATUS_UNAVAILABLE = 0,
	};

	Status get_status() const;

	// V2 prototype hooks (internal).
	Error _probe_start(double p_fps, int p_height);
	void _probe_stop();
	Dictionary _probe_get_stats() const;
	Ref<Image> _probe_get_last_frame() const;

	void shutdown();

protected:
	static void _bind_methods();

private:
	void _on_frame_post_draw();
	void _on_render_thread_step();

	playtrail::GpuCapture capture;
	bool connected = false;
};

} // namespace godot

VARIANT_ENUM_CAST(PlaytrailVideo::Status);
