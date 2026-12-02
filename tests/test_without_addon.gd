extends SceneTree
## Run in a copy of the project without addons/playtrail_video/ (see tests/run.sh):
## the game must start without the module, without any error.

func _init() -> void:
	var ok := not Engine.has_singleton("PlaytrailVideo")
	print(("ok   - " if ok else "FAIL - ") + "no singleton without the addon")
	quit(0 if ok else 1)
