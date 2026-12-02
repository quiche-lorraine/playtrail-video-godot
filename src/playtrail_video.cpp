#include "playtrail_video.h"

#include <algorithm>
#include <cstdio>
#include <random>

#include <godot_cpp/classes/display_server.hpp>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/os.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/time.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/core/object.hpp>

#include "encoding_backend.h"
#include "mf_encoder.h"
#include "vaapi_encoder.h"

#ifdef DEBUG_ENABLED
// Test-only backends: compiled in template_debug builds only.
#include "capture_backend.h"
#include "fake_backend.h"
#endif
#include "warn_once.h"

namespace godot {

namespace {
const int64_t MAX_REASON_LENGTH = 32;
} // namespace

PlaytrailVideo::PlaytrailVideo() {
	std::random_device device;
	char tag[8];
	std::snprintf(tag, sizeof(tag), "%04x", unsigned(device() & 0xffffu));
	session_tag = String(tag);
	// The writer thread only knows the singleton by id: it may outlive it.
	const ObjectID id = ObjectID(get_instance_id());
	writer.set_callbacks(
			[id](const String &p_path, const Dictionary &p_info) {
				if (Object *self = ObjectDB::get_instance(id)) {
					self->call_deferred("emit_signal", "clip_saved", p_path, p_info);
				}
			},
			[id](const String &p_path, const String &p_reason) {
				if (Object *self = ObjectDB::get_instance(id)) {
					self->call_deferred("emit_signal", "clip_failed", p_path, p_reason);
				}
			});
	_install_backend(_make_default_backend());
}

std::shared_ptr<playtrail::Backend> PlaytrailVideo::_make_default_backend() {
#ifdef _WIN32
	// Windows: the game's renderer, Media Foundation's H.264 encoder.
	return std::make_shared<playtrail::EncodingBackend>(std::make_unique<playtrail::AutoFrameSource>(), std::make_unique<playtrail::MfEncoder>());
#elif defined(__linux__)
	// Linux: the game's renderer, VA-API (Intel, AMD).
	return std::make_shared<playtrail::EncodingBackend>(std::make_unique<playtrail::AutoFrameSource>(), std::make_unique<playtrail::VaapiEncoder>());
#else
	return std::make_shared<playtrail::NullBackend>();
#endif
}

void PlaytrailVideo::_install_backend(std::shared_ptr<playtrail::Backend> p_backend) {
	std::atomic_store(&backend, std::move(p_backend));
	// Errors may come from any thread: they are handled on the main thread.
	backend->set_error_callback([this](const String &p_reason) {
		call_deferred("_on_backend_error", p_reason);
	});
	initialized = false;
}

void PlaytrailVideo::_ensure_initialized() {
	if (initialized) {
		return;
	}
	initialized = true;
	if (status == STATUS_DISABLED) {
		return;
	}
	String reason;
	if (backend->is_available(reason)) {
		status = STATUS_IDLE;
		status_reason = "";
	} else {
		status = STATUS_UNAVAILABLE;
		status_reason = reason;
	}
}

void PlaytrailVideo::_set_status(Status p_status, const String &p_reason) {
	const bool changed = status != p_status || status_reason != p_reason;
	status = p_status;
	status_reason = p_reason;
	if (changed) {
		emit_signal("status_changed", int(status), status_reason);
	}
}

Error PlaytrailVideo::_refuse(const String &p_reason) {
	playtrail::warn_once(p_reason);
	_set_status(STATUS_UNAVAILABLE, p_reason);
	return ERR_UNAVAILABLE;
}

void PlaytrailVideo::_disable(const String &p_reason) {
	if (status == STATUS_DISABLED) {
		return;
	}
	backend->stop();
	writer.abort_all("recording disabled");
	playtrail::warn_once("recording disabled for this session (" + p_reason + ").");
	_set_status(STATUS_DISABLED, p_reason);
}

// --- Public API --------------------------------------------------------------

PlaytrailVideo::Status PlaytrailVideo::get_status() {
	_ensure_initialized();
	return status;
}

String PlaytrailVideo::get_status_reason() {
	_ensure_initialized();
	return (status == STATUS_UNAVAILABLE || status == STATUS_DISABLED) ? status_reason : String();
}

bool PlaytrailVideo::is_available() {
	_ensure_initialized();
	return status != STATUS_UNAVAILABLE && status != STATUS_DISABLED;
}

Error PlaytrailVideo::start(const Dictionary &p_settings) {
	_ensure_initialized();
	if (status == STATUS_DISABLED) {
		return ERR_UNAVAILABLE;
	}
	if (status == STATUS_RECORDING || status == STATUS_PAUSED) {
		return ERR_ALREADY_IN_USE;
	}

	String notes;
	const playtrail::RecorderSettings requested = playtrail::RecorderSettings::from_dictionary(p_settings, notes);
	if (!notes.is_empty()) {
		playtrail::warn_once("settings adjusted: " + notes + ".");
	}

	// Protections (decision Q3): only in playtest builds, never from the editor
	// unless the game asks for it explicitly.
	OS *os = OS::get_singleton();
	if (!requested.required_feature.is_empty() && !os->has_feature(requested.required_feature)) {
		return _refuse("the '" + requested.required_feature + "' feature tag is missing (export the game with the Playtest preset).");
	}
	if (!requested.allow_in_editor && (os->has_feature("editor") || Engine::get_singleton()->is_editor_hint())) {
		return _refuse("running from the editor (set allow_in_editor to record there).");
	}
	String reason;
	if (!backend->is_available(reason)) {
		return _refuse(reason + ".");
	}
	if (!backend->start(requested, reason)) {
		_disable(reason);
		return ERR_UNAVAILABLE;
	}

	if (backend->needs_render_frames()) {
		_connect_render_frames();
	}
	if (!process_connected) {
		SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
		if (tree != nullptr) {
			tree->connect("process_frame", callable_mp(this, &PlaytrailVideo::_on_process_frame));
			process_connected = true;
		}
	}
	const double drop = guard.drop_seconds;
	const double recover = guard.recover_seconds;
	const double cost = guard.cost_seconds;
	const double budget = guard.budget_usec;
	guard = Guard();
	guard.budget_usec = budget;
	guard.drop_seconds = drop;
	guard.recover_seconds = recover;
	guard.cost_seconds = cost;
	paused_by_guard = false;
	next_segment_usec = 0;
	settings = requested;
	output_dir_absolute = ProjectSettings::get_singleton()->globalize_path(settings.output_dir);
	_set_status(STATUS_RECORDING, "");
	return OK;
}

void PlaytrailVideo::stop() {
	_ensure_initialized();
	if (status != STATUS_RECORDING && status != STATUS_PAUSED) {
		return;
	}
	backend->stop();
	writer.abort_all("stopped");
	_set_status(STATUS_IDLE, "");
}

String PlaytrailVideo::save_clip(double p_seconds, const String &p_reason) {
	_ensure_initialized();
	if (status != STATUS_RECORDING && status != STATUS_PAUSED) {
		return String();
	}
	playtrail::ClipWriter::Job job = _make_job(sanitize_reason(p_reason));
	job.seconds = std::clamp(p_seconds, 0.0, double(settings.buffer_seconds));
	const String path = job.path;
	writer.enqueue(std::move(job));
	return path;
}

playtrail::ClipWriter::Job PlaytrailVideo::_make_job(const String &p_reason) {
	const String reason = p_reason;
	const Dictionary now = Time::get_singleton()->get_datetime_dict_from_system(true);
	const String stamp = String::num_int64(int64_t(now["year"])).pad_zeros(4) +
			String::num_int64(int64_t(now["month"])).pad_zeros(2) +
			String::num_int64(int64_t(now["day"])).pad_zeros(2) + "-" +
			String::num_int64(int64_t(now["hour"])).pad_zeros(2) +
			String::num_int64(int64_t(now["minute"])).pad_zeros(2) +
			String::num_int64(int64_t(now["second"])).pad_zeros(2);
	clip_counter++;
	char counter[16];
	std::snprintf(counter, sizeof(counter), "%03lld", static_cast<long long>(clip_counter % 1000));
	const String name = "clip_" + stamp + "_" + session_tag + String(counter) + "_" + reason +
			"." + backend->file_extension();

	playtrail::ClipWriter::Job job;
	job.backend = backend;
	job.directory = output_dir_absolute;
	job.path = output_dir_absolute.path_join(name);
	job.reason = reason;
	job.max_disk_bytes = int64_t(settings.max_disk_mb) * 1024 * 1024;
	return job;
}

Dictionary PlaytrailVideo::get_settings() const {
	return settings.to_dictionary();
}

String PlaytrailVideo::sanitize_reason(const String &p_reason) {
	const String lower = p_reason.to_lower();
	String out;
	bool last_was_separator = false;
	for (int64_t i = 0; i < lower.length() && out.length() < MAX_REASON_LENGTH; i++) {
		const char32_t c = lower[i];
		const bool keep = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
		if (keep) {
			out += String::chr(c);
			last_was_separator = false;
		} else if (!last_was_separator && !out.is_empty()) {
			out += "_";
			last_was_separator = true;
		}
	}
	while (out.ends_with("_")) {
		out = out.substr(0, out.length() - 1);
	}
	return out.is_empty() ? String("clip") : out;
}

// --- Internal ------------------------------------------------------------------

void PlaytrailVideo::_on_backend_error(const String &p_reason) {
	if (status == STATUS_RECORDING || status == STATUS_PAUSED) {
		_disable(p_reason);
	}
}

#ifdef DEBUG_ENABLED
void PlaytrailVideo::_test_use_fake_backend() {
	if (status == STATUS_RECORDING || status == STATUS_PAUSED || status == STATUS_DISABLED) {
		return;
	}
	_install_backend(std::make_shared<playtrail::FakeBackend>());
	_ensure_initialized();
}
#endif // DEBUG_ENABLED

#ifdef DEBUG_ENABLED
void PlaytrailVideo::_test_inject_error(const String &p_reason) {
	if (auto *fake = dynamic_cast<playtrail::FakeBackend *>(backend.get())) {
		fake->inject_error(p_reason);
	}
}
#endif // DEBUG_ENABLED

double PlaytrailVideo::_fps_threshold() const {
	if (settings.min_game_fps > 0) {
		return settings.min_game_fps;
	}
	// Auto: 90 % of the game's target rate, at least 30 when the target allows it.
	double target = Engine::get_singleton()->get_max_fps();
	if (target <= 0.0) {
		DisplayServer *ds = DisplayServer::get_singleton();
		const double refresh = ds != nullptr ? ds->screen_get_refresh_rate() : -1.0;
		target = refresh > 0.0 ? refresh : 60.0;
	}
	const double threshold = 0.9 * target;
	return target > 33.4 ? std::max(threshold, 30.0) : threshold;
}

void PlaytrailVideo::_on_process_frame() {
	if (status != STATUS_RECORDING && status != STATUS_PAUSED) {
		guard.bucket_start_usec = 0;
		return;
	}
	const int64_t now = int64_t(Time::get_singleton()->get_ticks_usec());

	// Segment mode: ask for the GOPs encoded since the previous segment.
	if (settings.segment_seconds > 0) {
		const int64_t period = int64_t(settings.segment_seconds) * 1000000;
		if (next_segment_usec == 0) {
			next_segment_usec = now + period;
		} else if (now >= next_segment_usec) {
			next_segment_usec = std::max(next_segment_usec + period, now + period / 2);
			playtrail::ClipWriter::Job job = _make_job("segment");
			job.segment = true;
			writer.enqueue(std::move(job));
		}
	}

	if (guard.bucket_start_usec == 0) {
		guard.bucket_start_usec = now;
		guard.bucket_frames = 0;
		return;
	}
	guard.bucket_frames++;
	const double elapsed = double(now - guard.bucket_start_usec) / 1000000.0;
	if (elapsed < 0.5) {
		return; // decide on half-second buckets
	}
	const double fps = guard.bucket_frames / elapsed;
	guard.bucket_start_usec = now;
	guard.bucket_frames = 0;

	// 1. The game is too slow: pause, so that the playtest measures stay true.
	const double threshold = _fps_threshold();
	if (status == STATUS_RECORDING) {
		guard.below = fps < threshold ? guard.below + elapsed : 0.0;
		if (guard.below >= guard.drop_seconds) {
			guard.below = 0.0;
			if (guard.pauses >= guard.max_pauses) {
				_disable("the game runs below " + String::num(threshold, 0) + " fps too often");
				return;
			}
			guard.pauses++;
			backend->set_paused(true);
			paused_by_guard = true;
			_set_status(STATUS_PAUSED, "");
			return;
		}
	} else if (paused_by_guard) {
		guard.above = fps >= threshold ? guard.above + elapsed : 0.0;
		if (guard.above >= guard.recover_seconds) {
			guard.above = 0.0;
			backend->set_paused(false);
			paused_by_guard = false;
			_set_status(STATUS_RECORDING, "");
		}
	}

	// 2. The module itself costs too much on the render thread: capture half
	// as often, then stop.
	int64_t sum_nsec = 0;
	int64_t frames = 0;
	if (backend->take_render_cost(sum_nsec, frames) && frames > 0) {
		const double mean_usec = double(sum_nsec) / double(frames) / 1000.0;
		guard.over_budget = mean_usec > guard.budget_usec ? guard.over_budget + elapsed : 0.0;
		if (guard.over_budget >= guard.cost_seconds) {
			guard.over_budget = 0.0;
			if (guard.rate_reductions >= 1) {
				_disable("capture costs more than 0.1 ms per frame on this machine");
				return;
			}
			guard.rate_reductions++;
			backend->reduce_capture_rate();
		}
	}
}

#ifdef DEBUG_ENABLED
void PlaytrailVideo::_test_set_guard_timing(double p_drop_seconds, double p_recover_seconds, double p_cost_seconds, double p_budget_usec) {
	guard.budget_usec = p_budget_usec;
	guard.drop_seconds = p_drop_seconds;
	guard.recover_seconds = p_recover_seconds;
	guard.cost_seconds = p_cost_seconds;
}
#endif // DEBUG_ENABLED

#ifdef DEBUG_ENABLED
void PlaytrailVideo::_test_set_paused(bool p_paused) {
	if (p_paused && status == STATUS_RECORDING) {
		backend->set_paused(true);
		_set_status(STATUS_PAUSED, "");
	} else if (!p_paused && status == STATUS_PAUSED) {
		backend->set_paused(false);
		_set_status(STATUS_RECORDING, "");
	}
}
#endif // DEBUG_ENABLED

#ifdef DEBUG_ENABLED
void PlaytrailVideo::_test_use_capture_backend() {
	if (status == STATUS_RECORDING || status == STATUS_PAUSED || status == STATUS_DISABLED) {
		return;
	}
	auto capture_backend = std::make_shared<playtrail::CaptureOnlyBackend>();
	capture_backend->set_keep_last_frame(true);
	_install_backend(capture_backend);
	_ensure_initialized();
}
#endif // DEBUG_ENABLED

#ifdef DEBUG_ENABLED
void PlaytrailVideo::_test_use_test_encoder(const String &p_source) {
	// The whole pipeline (source, encoder, ring buffer, MP4) with the test
	// encoder: "synthetic" frames (headless), or the game's viewport through
	// the "gpu" capture (RenderingDevice: "vulkan" and "d3d12" are the same
	// source) or the "opengl" one.
	if (status == STATUS_RECORDING || status == STATUS_PAUSED || status == STATUS_DISABLED) {
		return;
	}
	std::unique_ptr<playtrail::FrameSource> source;
	if (p_source == "gpu" || p_source == "vulkan" || p_source == "d3d12") {
		source = std::make_unique<playtrail::RdFrameSource>();
	} else if (p_source == "opengl") {
		source = std::make_unique<playtrail::GlFrameSource>();
	} else {
		source = std::make_unique<playtrail::SyntheticFrameSource>();
	}
	_install_backend(std::make_shared<playtrail::EncodingBackend>(std::move(source), std::make_unique<playtrail::PcmTestEncoder>()));
	_ensure_initialized();
}

#ifdef DEBUG_ENABLED
void PlaytrailVideo::_test_use_pipeline(const String &p_source, const String &p_encoder) {
	// Like _test_use_test_encoder(), with a real encoder: "mf" (Windows) or
	// "vaapi" (Linux).
	if (status == STATUS_RECORDING || status == STATUS_PAUSED || status == STATUS_DISABLED) {
		return;
	}
	std::unique_ptr<playtrail::FrameSource> source;
	if (p_source == "gpu" || p_source == "vulkan" || p_source == "d3d12") {
		source = std::make_unique<playtrail::RdFrameSource>();
	} else if (p_source == "opengl") {
		source = std::make_unique<playtrail::GlFrameSource>();
	} else if (p_source == "auto") {
		source = std::make_unique<playtrail::AutoFrameSource>();
	} else {
		source = std::make_unique<playtrail::SyntheticFrameSource>();
	}
	std::unique_ptr<playtrail::Encoder> encoder;
#ifdef _WIN32
	if (p_encoder == "mf") {
		encoder = std::make_unique<playtrail::MfEncoder>();
	}
#endif
#ifdef __linux__
	if (p_encoder == "vaapi") {
		encoder = std::make_unique<playtrail::VaapiEncoder>();
	}
#endif
	if (!encoder) {
		encoder = std::make_unique<playtrail::PcmTestEncoder>();
	}
	_install_backend(std::make_shared<playtrail::EncodingBackend>(std::move(source), std::move(encoder)));
	_ensure_initialized();
}
#endif // DEBUG_ENABLED
#endif // DEBUG_ENABLED

#ifdef DEBUG_ENABLED
Dictionary PlaytrailVideo::_test_get_backend_stats() const {
	return backend ? backend->get_debug_stats() : Dictionary();
}
#endif // DEBUG_ENABLED

#ifdef DEBUG_ENABLED
Ref<Image> PlaytrailVideo::_test_get_last_frame() const {
	auto *capture_backend = dynamic_cast<playtrail::CaptureOnlyBackend *>(backend.get());
	PackedByteArray nv12;
	int w = 0;
	int h = 0;
	if (capture_backend == nullptr || !capture_backend->get_last_frame(nv12, w, h)) {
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
			uint8_t *px = dst + (int64_t(y) * w + x) * 3;
			px[0] = clamp8(luma + 1.5748 * cr);
			px[1] = clamp8(luma - 0.1873 * cb - 0.4681 * cr);
			px[2] = clamp8(luma + 1.8556 * cb);
		}
	}
	return Image::create_from_data(w, h, false, Image::FORMAT_RGB8, rgb);
}
#endif // DEBUG_ENABLED

void PlaytrailVideo::_connect_render_frames() {
	if (!connected) {
		RenderingServer::get_singleton()->connect("frame_post_draw", callable_mp(this, &PlaytrailVideo::_on_frame_post_draw));
		connected = true;
	}
}

void PlaytrailVideo::shutdown() {
	// Never block the game's exit (rule 2): every wait below is bounded. A
	// thread that does not return in time is left running, and what it uses is
	// kept alive (the library itself is pinned, see thread_util.h).
	writer.shutdown();
	if (backend && !backend->shutdown()) {
		new std::shared_ptr<playtrail::Backend>(backend); // intentionally never freed
	}
	if (process_connected) {
		SceneTree *tree = Object::cast_to<SceneTree>(Engine::get_singleton()->get_main_loop());
		if (tree != nullptr) {
			tree->disconnect("process_frame", callable_mp(this, &PlaytrailVideo::_on_process_frame));
		}
		process_connected = false;
	}
	if (connected) {
		RenderingServer *rs = RenderingServer::get_singleton();
		if (rs != nullptr) {
			rs->disconnect("frame_post_draw", callable_mp(this, &PlaytrailVideo::_on_frame_post_draw));
		}
		connected = false;
	}
}

void PlaytrailVideo::_on_frame_post_draw() {
	// With a separate render thread, Godot emits frame_post_draw on the main
	// thread (deferred). RenderingDevice must only be used on the render thread.
	RenderingServer *rs = RenderingServer::get_singleton();
	if (rs->is_on_render_thread()) {
		_on_render_thread_step();
	} else {
		rs->call_on_render_thread(callable_mp(this, &PlaytrailVideo::_on_render_thread_step));
	}
}

void PlaytrailVideo::_on_render_thread_step() {
	// The backend may be replaced on the main thread (tests): keep it alive here.
	std::shared_ptr<playtrail::Backend> current = std::atomic_load(&backend);
	if (current && current->needs_render_frames()) {
		current->on_render_frame();
	}
}

void PlaytrailVideo::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_status"), &PlaytrailVideo::get_status);
	ClassDB::bind_method(D_METHOD("get_status_reason"), &PlaytrailVideo::get_status_reason);
	ClassDB::bind_method(D_METHOD("is_available"), &PlaytrailVideo::is_available);
	ClassDB::bind_method(D_METHOD("start", "settings"), &PlaytrailVideo::start, DEFVAL(Dictionary()));
	ClassDB::bind_method(D_METHOD("stop"), &PlaytrailVideo::stop);
	ClassDB::bind_method(D_METHOD("save_clip", "seconds", "reason"), &PlaytrailVideo::save_clip, DEFVAL(0.0), DEFVAL(""));
	ClassDB::bind_method(D_METHOD("get_settings"), &PlaytrailVideo::get_settings);

	ADD_SIGNAL(MethodInfo("clip_saved", PropertyInfo(Variant::STRING, "path"), PropertyInfo(Variant::DICTIONARY, "info")));
	ADD_SIGNAL(MethodInfo("clip_failed", PropertyInfo(Variant::STRING, "path"), PropertyInfo(Variant::STRING, "reason")));
	ADD_SIGNAL(MethodInfo("status_changed", PropertyInfo(Variant::INT, "status"), PropertyInfo(Variant::STRING, "reason")));

	BIND_ENUM_CONSTANT(STATUS_UNAVAILABLE);
	BIND_ENUM_CONSTANT(STATUS_IDLE);
	BIND_ENUM_CONSTANT(STATUS_RECORDING);
	BIND_ENUM_CONSTANT(STATUS_PAUSED);
	BIND_ENUM_CONSTANT(STATUS_DISABLED);

#ifdef DEBUG_ENABLED
	ClassDB::bind_method(D_METHOD("_test_use_fake_backend"), &PlaytrailVideo::_test_use_fake_backend);
	ClassDB::bind_method(D_METHOD("_test_inject_error", "reason"), &PlaytrailVideo::_test_inject_error);
	ClassDB::bind_method(D_METHOD("_test_set_paused", "paused"), &PlaytrailVideo::_test_set_paused);
	ClassDB::bind_method(D_METHOD("_test_set_guard_timing", "drop_seconds", "recover_seconds", "cost_seconds", "budget_usec"), &PlaytrailVideo::_test_set_guard_timing, DEFVAL(100.0));
#endif // DEBUG_ENABLED
	ClassDB::bind_method(D_METHOD("_on_backend_error", "reason"), &PlaytrailVideo::_on_backend_error);

#ifdef DEBUG_ENABLED
	ClassDB::bind_method(D_METHOD("_test_use_capture_backend"), &PlaytrailVideo::_test_use_capture_backend);
	ClassDB::bind_method(D_METHOD("_test_use_test_encoder", "source"), &PlaytrailVideo::_test_use_test_encoder);
	ClassDB::bind_method(D_METHOD("_test_use_pipeline", "source", "encoder"), &PlaytrailVideo::_test_use_pipeline);
	ClassDB::bind_method(D_METHOD("_test_get_backend_stats"), &PlaytrailVideo::_test_get_backend_stats);
	ClassDB::bind_method(D_METHOD("_test_get_last_frame"), &PlaytrailVideo::_test_get_last_frame);
#endif // DEBUG_ENABLED
}

} // namespace godot
