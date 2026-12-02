extends SceneTree
## Manual check of the whole pipeline on the game's frames: Vulkan capture,
## test encoder, ring buffer, MP4. Needs a display (xvfb-run) and Forward+:
##   godot --path . -s res://tools/v7/vulkan_clip.gd -- --mode=discard --capture-hz=0.0001 --phase-s=60
## (the bench scene only renders the 3D scene here). Prints "CLIP <path>".


func _initialize() -> void:
	root.add_child(load("res://demo/v0_capture_bench/bench.tscn").instantiate())
	_run()


func _run() -> void:
	var video: Object = Engine.get_singleton("PlaytrailVideo")
	video._test_use_test_encoder("vulkan")
	var err: Error = video.start({"required_feature": "", "allow_in_editor": true, "output_dir": "user://v7_vulkan_clip"})
	print("start: %s %s" % [error_string(err), video.get_status_reason()])
	await create_timer(8.0).timeout
	video.save_clip(5.0, "vulkan")
	var result: Array = await video.clip_saved
	print("CLIP %s" % result[0])
	print("info %s" % [result[1]])
	video.stop()
	quit()
