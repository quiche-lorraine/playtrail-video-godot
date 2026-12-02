extends SceneTree
## Headless checks for the extension. Run with:
##   godot --headless --path . -s res://tests/test_extension.gd
## Exits with the number of failed checks.

const PROBE_FRAMES := 3

var _failures := 0
var _video: Object = null
var _frames := 0


func _init() -> void:
	_check(Engine.has_singleton("PlaytrailVideo"), "singleton PlaytrailVideo is registered")
	if not Engine.has_singleton("PlaytrailVideo"):
		_done()
		return
	_video = Engine.get_singleton("PlaytrailVideo")
	_check(_video.has_method("get_status"), "get_status() exists")
	_check(ClassDB.class_has_integer_constant("PlaytrailVideo", "STATUS_UNAVAILABLE"),
			"STATUS_UNAVAILABLE constant is bound")
	var unavailable := ClassDB.class_get_integer_constant("PlaytrailVideo", "STATUS_UNAVAILABLE")
	_check(_video.get_status() == unavailable, "status is UNAVAILABLE")


func _process(_delta: float) -> bool:
	if _video == null:
		return false
	_frames += 1
	if _frames == 1:
		# Headless has no RenderingDevice: the Vulkan capture is unavailable,
		# reported once (one warning, no error), and start() refuses.
		_video._test_use_capture_backend()
		_check(_video.get_status() == _video.STATUS_UNAVAILABLE, "capture unavailable without a GPU")
		_check(_video.get_status_reason().contains("RenderingDevice"), "the reason names the missing RenderingDevice")
		_check(_video.start({"required_feature": "", "allow_in_editor": true}) == ERR_UNAVAILABLE,
				"start() refused without a GPU")
	if _frames < PROBE_FRAMES:
		return false
	_video._test_use_test_encoder("opengl")
	_check(_video.get_status() == _video.STATUS_UNAVAILABLE and _video.get_status_reason().contains("OpenGL"),
			"the OpenGL capture is unavailable without OpenGL (%s)" % _video.get_status_reason())
	var stats: Dictionary = _video._test_get_backend_stats()
	_check(int(stats.get("captures", -1)) == 0, "nothing was captured")
	_check(_video.start({"required_feature": "", "allow_in_editor": true}) == ERR_UNAVAILABLE,
			"still refused on a second start()")
	_done()
	return false


func _done() -> void:
	print("tests: %d failure(s)" % _failures)
	quit(_failures)


func _check(condition: bool, label: String) -> void:
	if condition:
		print("ok   - " + label)
	else:
		_failures += 1
		print("FAIL - " + label)
