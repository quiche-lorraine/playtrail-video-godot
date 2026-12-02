extends SceneTree
## Manual check of the Compatibility (OpenGL) capture: records a clip of a
## frozen scene and saves Godot's own screenshot next to it, to compare them
## (orientation, colours). Needs a display:
##   xvfb-run -a godot --rendering-method gl_compatibility --path . -s res://tools/v11/gl_clip.gd \
##       -- --mode=render --phase-s=60 --static=1
## Prints "CLIP <path>", "REFERENCE <path>" and the capture statistics.


func _initialize() -> void:
	root.add_child(load("res://demo/v0_capture_bench/bench.tscn").instantiate())
	_run()


func _run() -> void:
	var video: Object = Engine.get_singleton("PlaytrailVideo")
	video._test_use_test_encoder("opengl")
	var err: Error = video.start({"required_feature": "", "allow_in_editor": true, "output_dir": "user://v11_gl_clip"})
	print("start: %s %s" % [error_string(err), video.get_status_reason()])
	await create_timer(5.0).timeout
	var reference := root.get_texture().get_image()
	var reference_path := ProjectSettings.globalize_path("user://v11_gl_clip/reference.png")
	DirAccess.make_dir_recursive_absolute(reference_path.get_base_dir())
	reference.save_png(reference_path)
	video.save_clip(2.0, "opengl")
	var result: Array = await video.clip_saved
	print("CLIP %s" % result[0])
	print("REFERENCE %s" % reference_path)
	print("stats %s" % [video._test_get_backend_stats()])
	video.stop()
	quit()
