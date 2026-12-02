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
		# Headless has no RenderingDevice: the V2 prototype must disable itself
		# quietly (one warning, no error) instead of failing.
		_check(_video._probe_start(30.0, 720) == ERR_UNAVAILABLE, "prototype capture refuses start() without a GPU")
	if _frames < PROBE_FRAMES:
		return false
	var stats: Dictionary = _video._probe_get_stats()
	_check(stats.get("failed", false), "prototype capture disabled itself without a GPU")
	_check(not String(stats.get("failure_reason", "")).is_empty(), "the reason is reported")
	_check(int(stats.get("captures", -1)) == 0, "nothing was captured")
	_video._probe_stop()
	_check(_video._probe_start(30.0, 720) == ERR_UNAVAILABLE and _video._probe_get_stats().get("active") == false,
			"a disabled capture does not restart in the same session")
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
