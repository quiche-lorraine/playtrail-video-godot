extends SceneTree
## Manual check of the cost guard on real rendering (needs a display and
## Vulkan): with a budget lowered to 1 us, the capture first halves its rate,
## then stops recording for the session.
##   xvfb-run -a godot --path . -s res://tools/v9/cost_guard.gd -- --mode=discard --capture-hz=0.0001 --phase-s=60


func _initialize() -> void:
	root.add_child(load("res://demo/v0_capture_bench/bench.tscn").instantiate())
	_run()


func _run() -> void:
	var video: Object = Engine.get_singleton("PlaytrailVideo")
	video._test_use_capture_backend()
	video._test_set_guard_timing(1000.0, 1000.0, 2.0, 1.0)
	video.status_changed.connect(func(s: int, r: String) -> void: print("status %d %s" % [s, r]))
	print("start: %s" % error_string(video.start({"required_feature": "", "allow_in_editor": true, "min_game_fps": 1})))
	for i in 6:
		await create_timer(1.0).timeout
		var stats: Dictionary = video._test_get_backend_stats()
		print("t=%ds captures=%d status=%d" % [i + 1, stats.get("captures", 0), video.get_status()])
	quit()
