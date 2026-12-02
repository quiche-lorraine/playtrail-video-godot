extends SceneTree
## Headless test of the segment mode: successive files cut on key frames,
## contiguous, each announced by clip_saved. Prints "CLIP <duration> <path>"
## for tests/run.sh, which checks the files with ffprobe and ffmpeg.
##   godot --headless --path . -s res://tests/test_segments.gd

const CLIP_DIR := "user://test_segments"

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
		"required_feature": "", "allow_in_editor": true, "fps": 30,
		"buffer_seconds": 10, "segment_seconds": 4, "output_dir": CLIP_DIR,
	})
	_check(err == OK, "start() in segment mode")
	await create_timer(13.5).timeout
	video.stop()

	_check(_failed.is_empty(), "no segment failed %s" % [_failed])
	_check(_saved.size() >= 2, "at least two segments in 13 s (%d)" % _saved.size())
	var previous_end := -1
	for entry in _saved:
		var path: String = entry[0]
		var info: Dictionary = entry[1]
		var duration: float = info.get("duration", 0.0)
		_check(info.get("reason") == "segment" and path.get_file().ends_with("_segment.mp4"), "%s is a segment" % path.get_file())
		# Whole GOPs of 2 s: about the requested 4 s, never less than one GOP.
		_check(duration >= 1.9 and duration <= 6.2, "%s lasts %.2f s" % [path.get_file(), duration])
		var start: int = info.get("start_ticks_msec", 0)
		if previous_end >= 0:
			_check(absi(start - previous_end) <= 50, "contiguous with the previous segment (gap %d ms)" % (start - previous_end))
		previous_end = info.get("end_ticks_msec", 0)
		print("CLIP %.3f %s" % [duration, path])

	print("tests: %d failure(s)" % _failures)
	quit(_failures)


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
