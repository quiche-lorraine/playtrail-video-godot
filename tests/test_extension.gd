extends SceneTree
## Headless checks for the extension. Run with:
##   godot --headless --path . -s res://tests/test_extension.gd
## Exits with the number of failed checks.

var _failures := 0


func _init() -> void:
	_check(Engine.has_singleton("PlaytrailVideo"), "singleton PlaytrailVideo is registered")
	if Engine.has_singleton("PlaytrailVideo"):
		var video: Object = Engine.get_singleton("PlaytrailVideo")
		_check(video.has_method("get_status"), "get_status() exists")
		_check(ClassDB.class_has_integer_constant("PlaytrailVideo", "STATUS_UNAVAILABLE"),
				"STATUS_UNAVAILABLE constant is bound")
		var unavailable := ClassDB.class_get_integer_constant("PlaytrailVideo", "STATUS_UNAVAILABLE")
		_check(video.get_status() == unavailable, "status is UNAVAILABLE in the V1 skeleton")
	print("tests: %d failure(s)" % _failures)
	quit(_failures)


func _check(condition: bool, label: String) -> void:
	if condition:
		print("ok   - " + label)
	else:
		_failures += 1
		print("FAIL - " + label)
