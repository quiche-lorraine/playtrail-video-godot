extends SceneTree
## Headless test of the performance guard (decision Q4): a slow game pauses
## the capture, a fast game resumes it, and after three pauses a further drop
## stops recording for the session.
##   godot --headless --path . -s res://tests/test_guard.gd

var _failures := 0
var _slow := false
var _statuses: Array[int] = []


func _initialize() -> void:
	_run()


func _process(_delta: float) -> bool:
	if _slow:
		OS.delay_msec(50) # about 20 fps: under the 30 fps threshold
	return false


func _run() -> void:
	var video: Object = Engine.get_singleton("PlaytrailVideo")
	video.status_changed.connect(func(status: int, _reason: String) -> void: _statuses.append(status))
	video._test_use_test_encoder("synthetic")
	video._test_set_guard_timing(1.0, 1.0, 1000.0)
	var err: Error = video.start({
		"required_feature": "", "allow_in_editor": true, "min_game_fps": 30,
		"output_dir": "user://test_guard_clips",
	})
	_check(err == OK, "start()")
	await create_timer(1.5).timeout
	_check(video.get_status() == video.STATUS_RECORDING, "recording while the game is fast")

	for i in 3:
		_slow = true
		await _wait_for(func() -> bool: return video.get_status() == video.STATUS_PAUSED, 4.0)
		_check(video.get_status() == video.STATUS_PAUSED, "drop %d: paused when the game is slow" % (i + 1))
		_slow = false
		await _wait_for(func() -> bool: return video.get_status() == video.STATUS_RECORDING, 4.0)
		_check(video.get_status() == video.STATUS_RECORDING, "drop %d: recording again when the game is fast" % (i + 1))

	_slow = true
	await _wait_for(func() -> bool: return video.get_status() == video.STATUS_DISABLED, 4.0)
	_slow = false
	_check(video.get_status() == video.STATUS_DISABLED, "after three pauses, a fourth drop stops recording")
	_check(video.get_status_reason().contains("fps"), "the reason names the frame rate (%s)" % video.get_status_reason())
	_check(video.start({"required_feature": "", "allow_in_editor": true}) == ERR_UNAVAILABLE, "stopped for the session")

	var expected: Array[int] = [
		video.STATUS_RECORDING, video.STATUS_PAUSED, video.STATUS_RECORDING, video.STATUS_PAUSED,
		video.STATUS_RECORDING, video.STATUS_PAUSED, video.STATUS_RECORDING, video.STATUS_DISABLED,
	]
	_check(_statuses == expected, "status sequence %s" % [_statuses])
	print("tests: %d failure(s)" % _failures)
	quit(_failures)


func _wait_for(condition: Callable, timeout_s: float) -> void:
	var deadline := Time.get_ticks_msec() + int(timeout_s * 1000.0)
	while not condition.call() and Time.get_ticks_msec() < deadline:
		await process_frame


func _check(condition: bool, label: String) -> void:
	if condition:
		print("ok   - " + label)
	else:
		_failures += 1
		print("FAIL - " + label)
