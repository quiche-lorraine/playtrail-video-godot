extends SceneTree
## Rule 2: quitting never waits for the encoder or the writer. Records a few
## seconds, asks for the whole buffer as a clip, and quits at once. Prints the
## time of the quit request ("QUIT_AT <unix msec>"); tests/run.sh measures
## how long the process takes to end after it.
##   godot --headless --path . -s res://tests/test_shutdown.gd


func _initialize() -> void:
	_run()


func _run() -> void:
	var video: Object = Engine.get_singleton("PlaytrailVideo")
	video._test_use_test_encoder("synthetic")
	video.start({"required_feature": "", "allow_in_editor": true, "height": 720, "output_dir": "user://test_shutdown_clips"})
	await create_timer(4.0).timeout
	var path: String = video.save_clip(0.0, "at_exit")
	print("ok   - clip requested just before quitting: %s" % (path != ""))
	print("QUIT_AT %d" % int(Time.get_unix_time_from_system() * 1000.0))
	quit(0)
