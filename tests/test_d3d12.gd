extends SceneTree
## Windows only, with a window and the Direct3D 12 driver (WARP in CI):
##   godot --path . --rendering-driver d3d12 -s res://tests/test_d3d12.gd [-- --require-d3d12]
## 1. The Direct3D 12 capture alone, on a still scene: the captured frame is
##    compared with Godot's own screenshot (PSNR).
## 2. The default pipeline of the module on Windows (capture chosen from the
##    renderer, Media Foundation): a clip, printed as "CLIP <duration> <path>"
##    for the clip checks.
## Elsewhere, or on another driver, it reports that it was skipped (or fails,
## with --require-d3d12).

const MIN_PSNR_DB := 30.0

var _failures := 0
var _saved: Array = []
var _failed: Array = []
var _video: Object = null


func _initialize() -> void:
	_run()


func _run() -> void:
	var driver := RenderingServer.get_current_rendering_driver_name()
	if OS.get_name() != "Windows" or driver != "d3d12":
		# In CI, a fallback to another driver must not pass silently.
		var required := "--require-d3d12" in OS.get_cmdline_user_args()
		print("%s - needs Windows and the d3d12 driver (here: %s, %s)" % ["FAIL" if required else "skip", OS.get_name(), driver])
		quit(1 if required else 0)
		return
	print("adapter: %s (%s)" % [RenderingServer.get_video_adapter_name(), RenderingServer.get_video_adapter_api_version()])
	_build_scene()
	_video = Engine.get_singleton("PlaytrailVideo")
	_video.clip_saved.connect(func(path: String, info: Dictionary) -> void: _saved.append([path, info]))
	_video.clip_failed.connect(func(path: String, reason: String) -> void: _failed.append([path, reason]))
	# A software GPU is slow: keep the fps guard out of the way.
	_video._test_set_guard_timing(1000.0, 1.0, 1000.0, 100000.0)
	await process_frame
	await _check_capture()
	await _check_clip()
	_done()


func _check_capture() -> void:
	_video._test_use_capture_backend()
	_check(_video.get_status() == _video.STATUS_IDLE, "the Direct3D 12 capture is available (%s)" % _video.get_status_reason())
	var err: Error = _video.start({"required_feature": "", "allow_in_editor": true, "height": 720, "fps": 30})
	_check(err == OK, "start() with the capture backend")
	if err != OK:
		return
	await create_timer(3.0).timeout
	var stats: Dictionary = _video._test_get_backend_stats()
	print("capture stats %s" % [stats])
	_check(stats.get("driver") == "d3d12", "captured through Direct3D 12")
	_check(not stats.get("failed", true), "no capture failure (%s)" % stats.get("failure_reason"))
	_check(int(stats.get("frames_read", 0)) > 0, "frames read back by the CPU (%d)" % int(stats.get("frames_read", 0)))
	var expected_readback := "cpu_heap" if stats.get("d3d12_uma", false) else "copy_queue"
	var forced := OS.get_environment("PLAYTRAIL_VIDEO_D3D12_READBACK")
	if not forced.is_empty():
		expected_readback = forced
	_check(stats.get("d3d12_readback") == expected_readback,
			"read back with %s (%s, uma: %s)" % [expected_readback, stats.get("d3d12_readback"), stats.get("d3d12_uma")])
	_check(int(stats.get("d3d12_read_failures", 1)) == 0, "no read-back failure")
	var img: Image = _video._test_get_last_frame()
	_check(img != null, "a captured frame")
	if img != null:
		img.save_png("user://test_d3d12_capture.png")
		var psnr := _psnr_against_screenshot(img)
		print("PSNR against Godot's screenshot: %.2f dB" % psnr)
		_check(psnr >= MIN_PSNR_DB, "the captured frame matches the screen (%.1f dB, at least %.0f)" % [psnr, MIN_PSNR_DB])
	_video.stop()
	await create_timer(0.5).timeout


func _check_clip() -> void:
	_video._test_use_pipeline("auto", "mf")
	_check(_video.get_status() == _video.STATUS_IDLE, "the default pipeline is available (%s)" % _video.get_status_reason())
	var err: Error = _video.start({
		"required_feature": "", "allow_in_editor": true, "height": 720, "fps": 30,
		"buffer_seconds": 10, "output_dir": "user://test_d3d12",
	})
	_check(err == OK, "start() with the default pipeline")
	if err != OK:
		return
	await create_timer(6.0).timeout
	_check(_video.get_status() == _video.STATUS_RECORDING, "still recording (%s)" % _video.get_status_reason())
	var path: String = _video.save_clip(3.0, "d3d12")
	var deadline := Time.get_ticks_msec() + 15000
	while _saved.is_empty() and _failed.is_empty() and Time.get_ticks_msec() < deadline:
		await process_frame
	_check(_failed.is_empty(), "no clip failed %s" % [_failed])
	_check(_saved.size() == 1 and _saved[0][0] == path, "clip saved")
	if _saved.size() == 1:
		var info: Dictionary = _saved[0][1]
		var duration: float = info.get("duration", 0.0)
		print("encoder: %s" % info.get("encoder"))
		_check(String(info.get("encoder")).begins_with("mf_"), "encoded by Media Foundation (%s)" % info.get("encoder"))
		_check(duration >= 1.0, "clip lasts %.2f s" % duration)
		print("CLIP %.3f %s" % [duration, path])
	print("pipeline stats %s" % [_video._test_get_backend_stats()])
	_video.stop()


## A still, colourful scene: the capture is compared with the screen.
func _build_scene() -> void:
	root.size = Vector2i(1280, 720)
	var scene := Node3D.new()
	var env := WorldEnvironment.new()
	env.environment = Environment.new()
	env.environment.background_mode = Environment.BG_COLOR
	env.environment.background_color = Color(0.15, 0.25, 0.4)
	scene.add_child(env)
	var light := DirectionalLight3D.new()
	light.rotation_degrees = Vector3(-50, 30, 0)
	scene.add_child(light)
	var camera := Camera3D.new()
	camera.position = Vector3(0, 2, 7)
	camera.rotation_degrees = Vector3(-12, 0, 0)
	scene.add_child(camera)
	var colors := [Color.RED, Color.GREEN, Color.BLUE, Color.YELLOW, Color.WHITE]
	for i in colors.size():
		var mesh := MeshInstance3D.new()
		mesh.mesh = BoxMesh.new()
		var material := StandardMaterial3D.new()
		material.albedo_color = colors[i]
		mesh.material_override = material
		mesh.position = Vector3(-4 + i * 2, 1, 0)
		mesh.rotation_degrees = Vector3(20, 30 * i, 0)
		scene.add_child(mesh)
	root.add_child(scene)


func _psnr_against_screenshot(captured: Image) -> float:
	var reference := root.get_texture().get_image()
	reference.convert(Image.FORMAT_RGB8)
	reference.resize(captured.get_width(), captured.get_height(), Image.INTERPOLATE_BILINEAR)
	var a := captured.get_data()
	var b := reference.get_data()
	if a.size() != b.size():
		return -1.0
	var sum := 0.0
	for i in range(0, a.size(), 3):
		for c in 3:
			var d := float(a[i + c]) - float(b[i + c])
			sum += d * d
	var mse := sum / float(a.size())
	return 99.0 if mse == 0.0 else 10.0 * log(255.0 * 255.0 / mse) / log(10.0)


func _done() -> void:
	print("tests: %d failure(s)" % _failures)
	quit(_failures)


func _check(condition: bool, label: String) -> void:
	if condition:
		print("ok   - " + label)
	else:
		_failures += 1
		print("FAIL - " + label)
