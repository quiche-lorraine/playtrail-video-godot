extends SceneTree
## Headless test of the ring buffer and the MP4 clips, with the whole pipeline
## (synthetic frames, test encoder, ring buffer, muxer).
##   godot --headless --path . -s res://tests/test_clips.gd
## Prints "CLIP <duration> <path>" for each clip, so that tests/run.sh can
## check the files with ffprobe and ffmpeg. Exits with the number of failures.

const CLIP_DIR := "user://test_clips_mp4"
const BUFFER_SECONDS := 10
const RECORD_SECONDS := 15.0

var _failures := 0
var _saved: Array = []
var _failed: Array = []


func _initialize() -> void:
	_run()


func _run() -> void:
	var video: Object = Engine.get_singleton("PlaytrailVideo")
	video.clip_saved.connect(func(path: String, info: Dictionary) -> void: _saved.append([path, info]))
	video.clip_failed.connect(func(path: String, reason: String) -> void: _failed.append([path, reason]))
	_clean()

	video._test_use_test_encoder("synthetic")
	var err: Error = video.start({
		"required_feature": "", "allow_in_editor": true, "height": 240, "fps": 30,
		"buffer_seconds": BUFFER_SECONDS, "output_dir": CLIP_DIR,
	})
	_check(err == OK, "start() with the test encoder")
	_check(video.save_clip(5.0, "too_early") != "", "save_clip() accepted at once")
	await _wait_for(func() -> bool: return _saved.size() + _failed.size() >= 1, 3.0)
	# The very first frame is a key frame: a clip may already exist, or fail if
	# nothing was encoded yet. Either way, exactly one answer.
	_check(_saved.size() + _failed.size() == 1, "an early clip gets exactly one answer")
	_saved.clear()
	_failed.clear()

	await create_timer(RECORD_SECONDS).timeout
	var short_clip: String = video.save_clip(6.0, "short")
	var whole_clip: String = video.save_clip(0.0, "whole")
	await _wait_for(func() -> bool: return _saved.size() + _failed.size() >= 2, 10.0)
	_check(_failed.is_empty(), "no clip failed %s" % [_failed])
	_check(_saved.size() == 2, "two clips saved")

	for entry in _saved:
		var path: String = entry[0]
		var info: Dictionary = entry[1]
		var duration: float = info.get("duration", 0.0)
		var label := path.get_file()
		_check(path.ends_with(".mp4"), "%s is an MP4 file" % label)
		_check(FileAccess.file_exists(path) and not FileAccess.file_exists(path + ".tmp"), "%s is complete" % label)
		_check(info.get("encoder") == "pcm_test" and info.get("height") == 240 and info.get("width") == 426,
				"%s info: encoder and size" % label)
		_check(info.get("end_ticks_msec", 0) - info.get("start_ticks_msec", 0) == roundi(duration * 1000.0),
				"%s info: start and end ticks" % label)
		if path == short_clip:
			# Starts on the key frame at or before the wanted time (one every 2 s).
			_check(duration >= 6.0 and duration <= 8.2, "short clip lasts %.2f s (6 to 8 s)" % duration)
		elif path == whole_clip:
			# The ring keeps the window plus, at most, one extra GOP.
			_check(duration >= BUFFER_SECONDS and duration <= BUFFER_SECONDS + 2.2,
					"whole buffer lasts %.2f s (%d to %d s)" % [duration, BUFFER_SECONDS, BUFFER_SECONDS + 2])
		print("CLIP %.3f %s" % [duration, path])

	video.stop()
	print("tests: %d failure(s)" % _failures)
	quit(_failures)


func _wait_for(condition: Callable, timeout_s: float) -> void:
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
