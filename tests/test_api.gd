extends SceneTree
## Headless test of the public API (docs/api.md), with the test backend.
##   godot --headless --path . -s res://tests/test_api.gd
## Exits with the number of failed checks.

const CLIP_DIR := "user://test_clips"

var _failures := 0
var _video: Object
var _statuses: Array[int] = []
var _saved: Array = []
var _failed: Array = []


func _initialize() -> void:
	_run()


func _run() -> void:
	_video = Engine.get_singleton("PlaytrailVideo")
	# The documented way to use the API, on an untyped object.
	_video.status_changed.connect(func(status: int, _reason: String) -> void: _statuses.append(status))
	_video.clip_saved.connect(func(path: String, info: Dictionary) -> void: _saved.append([path, info]))
	_video.clip_failed.connect(func(path: String, reason: String) -> void: _failed.append([path, reason]))

	# Headless: no GPU renderer, so nothing to capture (and no GPU to encode).
	_check(_video.get_status() == _video.STATUS_UNAVAILABLE, "unavailable when headless")
	_check(not _video.is_available(), "is_available() is false")
	_check(_video.get_status_reason().contains("headless"), "the reason says why (%s)" % _video.get_status_reason())
	_check(_video.start({"required_feature": "", "allow_in_editor": true}) == ERR_UNAVAILABLE,
			"start() refused when unavailable")
	_check(_video.save_clip(5.0) == "", "save_clip() returns an empty path when not recording")

	# From here, the test backend.
	_video._test_use_fake_backend()
	_check(_video.get_status() == _video.STATUS_IDLE, "idle with a working backend")
	_check(_video.is_available(), "is_available() is true")
	_check(_video.start() == ERR_UNAVAILABLE, "refused without the playtest feature tag")
	_check(_video.get_status_reason().contains("playtest"), "the reason names the feature tag")
	# The tests run with the editor binary: OS.has_feature("editor") is true.
	_check(_video.start({"required_feature": ""}) == ERR_UNAVAILABLE, "refused when run from the editor")
	_check(_video.get_status_reason().contains("editor"), "the reason names the editor")

	_clean()
	var err: Error = _video.start({
		"required_feature": "", "allow_in_editor": true, "height": 5000, "fps": 30,
		"buffer_seconds": 10, "output_dir": CLIP_DIR, "nonsense": 1,
	})
	_check(err == OK, "start() with the protections lifted")
	_check(_video.get_status() == _video.STATUS_RECORDING, "recording")
	_check(_video.get_status_reason() == "", "no reason while recording")
	var settings: Dictionary = _video.get_settings()
	_check(settings.get("height") == 1080, "height clamped to 1080")
	_check(settings.get("buffer_seconds") == 10, "buffer_seconds taken as is")
	_check(not settings.has("nonsense"), "unknown setting ignored")
	_check(_video.start() == ERR_ALREADY_IN_USE, "second start() refused")

	await create_timer(2.5).timeout
	var path: String = _video.save_clip(1.0, "Feedback F8!")
	_check(path.is_absolute_path(), "save_clip() returns an absolute path at once")
	_check(path.get_file().ends_with("_feedback_f8.fake"), "reason sanitized in the file name (%s)" % path.get_file())
	var name_pattern := RegEx.create_from_string("^clip_\\d{8}-\\d{6}_[0-9a-f]{4}\\d{3}_feedback_f8\\.fake$")
	_check(name_pattern.search(path.get_file()) != null, "file name follows docs/api.md")
	await _wait_for(func() -> bool: return _saved.size() + _failed.size() >= 1)
	_check(_saved.size() == 1 and _saved[0][0] == path, "clip_saved emitted with the same path")
	if _saved.size() == 1:
		var info: Dictionary = _saved[0][1]
		for key in ["reason", "duration", "start_ticks_msec", "end_ticks_msec", "width", "height", "fps", "bytes", "dropped_frames", "encoder"]:
			_check(info.has(key), "info has '%s'" % key)
		_check(info.get("reason") == "feedback_f8", "info reason")
		# Starts on the key frame at or before the wanted time (key frame every 2 s).
		_check(info.get("duration", 0.0) >= 1.0 and info.get("duration", 0.0) <= 3.1, "duration %.2f s" % info.get("duration", 0.0))
		_check(info.get("end_ticks_msec", 0) > info.get("start_ticks_msec", 0), "start and end ticks")
		_check(FileAccess.file_exists(path), "the clip file exists")
		_check(not FileAccess.file_exists(path + ".tmp"), "no temporary file left")
		var file := FileAccess.open(path, FileAccess.READ)
		_check(file != null and file.get_length() == info.get("bytes"), "info bytes match the file size")

	# Pause (driven by the performance guard from V9).
	_video._test_set_paused(true)
	_check(_video.get_status() == _video.STATUS_PAUSED, "paused")
	_check(_video.save_clip(1.0, "paused") != "", "save_clip() still works while paused")
	_video._test_set_paused(false)
	_check(_video.get_status() == _video.STATUS_RECORDING, "recording again")
	await _wait_for(func() -> bool: return _saved.size() + _failed.size() >= 2)
	_check(_saved.size() == 2, "the clip requested during the pause is saved")

	# stop() abandons the clip being written instead of waiting for it.
	var pending: String = _video.save_clip(0.0, "pending")
	_video.stop()
	_check(_video.get_status() == _video.STATUS_IDLE, "idle after stop()")
	_check(_video.save_clip(1.0) == "", "save_clip() after stop() returns an empty path")
	await _wait_for(func() -> bool: return _saved.size() + _failed.size() >= 3)
	var outcome := _saved.size() + _failed.size()
	_check(outcome == 3, "the pending clip is either saved or failed, exactly once")
	_check(not FileAccess.file_exists(pending + ".tmp"), "no temporary file left after stop()")

	# An asynchronous error disables recording for the session.
	_check(_video.start({"required_feature": "", "allow_in_editor": true, "output_dir": CLIP_DIR}) == OK,
			"start() again after stop()")
	_video._test_inject_error("encoder lost")
	await _wait_for(func() -> bool: return _video.get_status() == _video.STATUS_DISABLED)
	_check(_video.get_status() == _video.STATUS_DISABLED, "disabled after an encoder error")
	_check(_video.get_status_reason() == "encoder lost", "the reason is reported")
	_check(not _video.is_available(), "is_available() is false once disabled")
	_check(_video.start({"required_feature": "", "allow_in_editor": true}) == ERR_UNAVAILABLE,
			"start() refused for the rest of the session")
	_check(_video.save_clip(1.0) == "", "no clip once disabled")
	_video._test_use_fake_backend()
	_check(_video.get_status() == _video.STATUS_DISABLED, "a new backend does not lift DISABLED")

	var expected: Array[int] = [
		_video.STATUS_UNAVAILABLE, _video.STATUS_RECORDING, _video.STATUS_PAUSED,
		_video.STATUS_RECORDING, _video.STATUS_IDLE, _video.STATUS_RECORDING, _video.STATUS_DISABLED,
	]
	_check(_statuses.slice(_statuses.size() - expected.size()) == expected, "status_changed sequence %s" % [_statuses])

	_clean()
	print("tests: %d failure(s)" % _failures)
	quit(_failures)


func _wait_for(condition: Callable, timeout_s: float = 5.0) -> void:
	var deadline := Time.get_ticks_msec() + int(timeout_s * 1000.0)
	while not condition.call() and Time.get_ticks_msec() < deadline:
		await process_frame


func _clean() -> void:
	var dir := ProjectSettings.globalize_path(CLIP_DIR)
	if not DirAccess.dir_exists_absolute(dir):
		return
	for file in DirAccess.get_files_at(dir):
		DirAccess.remove_absolute(dir.path_join(file))


func _check(condition: bool, label: String) -> void:
	if condition:
		print("ok   - " + label)
	else:
		_failures += 1
		print("FAIL - " + label)
