extends SceneTree
## Windows only: the Media Foundation H.264 encoder, fed with synthetic frames,
## through the whole pipeline (ring buffer, MP4). Prints "CLIP <duration> <path>"
## for the clip checks. Elsewhere, it reports that it was skipped.
##   godot --headless --path . -s res://tests/test_mf.gd

var _failures := 0
var _saved: Array = []
var _failed: Array = []


func _initialize() -> void:
	_run()


func _run() -> void:
	if OS.get_name() != "Windows":
		print("skip - Media Foundation is Windows only")
		quit(0)
		return
	var video: Object = Engine.get_singleton("PlaytrailVideo")
	video.clip_saved.connect(func(path: String, info: Dictionary) -> void: _saved.append([path, info]))
	video.clip_failed.connect(func(path: String, reason: String) -> void: _failed.append([path, reason]))
	video._test_use_pipeline("synthetic", "mf")
	print("Media Foundation status: %d %s" % [video.get_status(), video.get_status_reason()])
	_check(video.get_status() == video.STATUS_IDLE, "an H.264 encoder is available in Media Foundation")
	var err: Error = video.start({
		"required_feature": "", "allow_in_editor": true, "height": 720, "fps": 30,
		"buffer_seconds": 10, "output_dir": "user://test_mf",
	})
	_check(err == OK, "start() with Media Foundation")
	if err != OK:
		_done()
		return
	await create_timer(7.0).timeout
	_check(video.get_status() == video.STATUS_RECORDING, "still recording (%s)" % video.get_status_reason())
	var path: String = video.save_clip(4.0, "mf")
	var deadline := Time.get_ticks_msec() + 10000
	while _saved.is_empty() and _failed.is_empty() and Time.get_ticks_msec() < deadline:
		await process_frame
	_check(_failed.is_empty(), "no clip failed %s" % [_failed])
	_check(_saved.size() == 1 and _saved[0][0] == path, "clip saved")
	if _saved.size() == 1:
		var info: Dictionary = _saved[0][1]
		var duration: float = info.get("duration", 0.0)
		print("encoder: %s" % info.get("encoder"))
		_check(String(info.get("encoder")).begins_with("mf_"), "encoded by Media Foundation (%s)" % info.get("encoder"))
		_check(duration >= 4.0 and duration <= 6.3, "clip lasts %.2f s (4 to 6 s)" % duration)
		_check(info.get("width") == 1280 and info.get("height") == 720, "1280x720")
		print("CLIP %.3f %s" % [duration, path])
	print("stats %s" % [video._test_get_backend_stats()])
	video.stop()
	_done()


func _done() -> void:
	print("tests: %d failure(s)" % _failures)
	quit(_failures)


func _check(condition: bool, label: String) -> void:
	if condition:
		print("ok   - " + label)
	else:
		_failures += 1
		print("FAIL - " + label)
