#pragma once

#include <memory>

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/object.hpp>
#include <godot_cpp/core/binder_common.hpp>
#include <godot_cpp/variant/dictionary.hpp>

#include "backend.h"
#include "clip_writer.h"
#include "settings.h"

namespace godot {

// Engine singleton exposed to GDScript as "PlaytrailVideo". Public API:
// docs/api.md. Methods starting with an underscore are internal (tests and the
// measurement scene) and not part of the API.
class PlaytrailVideo : public Object {
	GDCLASS(PlaytrailVideo, Object)

public:
	static constexpr const char *SINGLETON_NAME = "PlaytrailVideo";

	enum Status {
		STATUS_UNAVAILABLE = 0,
		STATUS_IDLE = 1,
		STATUS_RECORDING = 2,
		STATUS_PAUSED = 3,
		STATUS_DISABLED = 4,
	};

	PlaytrailVideo();

	// Public API.
	Status get_status();
	String get_status_reason();
	bool is_available();
	Error start(const Dictionary &p_settings = Dictionary());
	void stop();
	String save_clip(double p_seconds = 0.0, const String &p_reason = "");
	Dictionary get_settings() const;

	// Internal: tests and measurements.
	void _test_use_fake_backend();
	void _test_use_capture_backend();
	void _test_use_test_encoder(const String &p_source);
	void _test_inject_error(const String &p_reason);
	void _test_set_paused(bool p_paused);
	Dictionary _test_get_backend_stats() const;
	Ref<Image> _test_get_last_frame() const;
	// Internal: called deferred on the main thread.
	void _on_backend_error(const String &p_reason);

	void shutdown();

	static String sanitize_reason(const String &p_reason);

protected:
	static void _bind_methods();

private:
	void _ensure_initialized();
	void _set_status(Status p_status, const String &p_reason);
	Error _refuse(const String &p_reason);
	void _disable(const String &p_reason);
	void _install_backend(std::shared_ptr<playtrail::Backend> p_backend);
	void _connect_render_frames();
	void _on_frame_post_draw();
	void _on_render_thread_step();

	std::shared_ptr<playtrail::Backend> backend;
	playtrail::ClipWriter writer;
	playtrail::RecorderSettings settings;
	String output_dir_absolute;
	Status status = STATUS_UNAVAILABLE;
	String status_reason;
	bool initialized = false;
	String session_tag;
	int64_t clip_counter = 0;

	bool connected = false;
};

} // namespace godot

VARIANT_ENUM_CAST(PlaytrailVideo::Status);
