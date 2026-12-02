extends Node3D
## Playtrail Video demo: a small animated scene; F8 saves the last 20 seconds.
##
## The demo only uses the public API (docs/api.md). It records with Media
## Foundation on Windows and VA-API on Linux (Intel, AMD); elsewhere the module
## reports itself unavailable. To see the whole chain without an encoder, run a
## debug build with the test encoder:
##   godot --path . -- --test-encoder
## (internal hook, debug builds only; the clips are large, raw pictures).

const CLIP_SECONDS := 20.0

var _video: Object = null
var _label: Label
var _last_clip := ""
var _t := 0.0
var _cubes: Array[MeshInstance3D] = []


func _ready() -> void:
	_build_scene()
	if not Engine.has_singleton("PlaytrailVideo"):
		_show("Module absent from this build: nothing is recorded.")
		return
	_video = Engine.get_singleton("PlaytrailVideo")
	_video.status_changed.connect(func(_status: int, _reason: String) -> void: _refresh())
	_video.clip_saved.connect(_on_clip_saved)
	_video.clip_failed.connect(func(_path: String, reason: String) -> void: _last_clip = "clip failed: " + reason; _refresh())
	if "--test-encoder" in OS.get_cmdline_user_args() and _video.has_method("_test_use_test_encoder"):
		var source := "opengl" if RenderingServer.get_rendering_device() == null else "vulkan"
		_video._test_use_test_encoder(source)
	# A game made for Playtrail does not call start() itself: the SDK does,
	# when the three activation conditions are met. Here the protections are
	# lifted so that the demo records from the editor too.
	_video.start({"required_feature": "", "allow_in_editor": true})
	_refresh()


func _process(delta: float) -> void:
	_t += delta
	for i in _cubes.size():
		_cubes[i].rotation = Vector3(_t * 0.8 + i, _t * 1.3 + i * 0.5, 0.0)
		_cubes[i].position.y = 1.0 + sin(_t * 2.0 + i) * 0.5


func _unhandled_input(event: InputEvent) -> void:
	if event is InputEventKey and event.pressed and not event.echo and event.keycode == KEY_F8 and _video != null:
		var path: String = _video.save_clip(CLIP_SECONDS, "manual")
		_last_clip = "writing " + path.get_file() if path != "" else "not recording: no clip"
		_refresh()


func _on_clip_saved(path: String, info: Dictionary) -> void:
	_last_clip = "saved %s (%.1f s, %d KB, %s)" % [path.get_file(), info.get("duration", 0.0),
			int(info.get("bytes", 0)) / 1024, info.get("encoder", "?")]
	_refresh()


func _refresh() -> void:
	if _video == null:
		return
	var names := ["UNAVAILABLE", "IDLE", "RECORDING", "PAUSED", "DISABLED"]
	var status: int = _video.get_status()
	var text := "PlaytrailVideo: %s" % names[status]
	if _video.get_status_reason() != "":
		text += " (%s)" % _video.get_status_reason()
	if status == _video.STATUS_RECORDING or status == _video.STATUS_PAUSED:
		text += "\nF8: save the last %d seconds" % CLIP_SECONDS
	if _last_clip != "":
		text += "\n" + _last_clip
	_show(text)


func _show(text: String) -> void:
	_label.text = text


func _build_scene() -> void:
	var env := Environment.new()
	env.background_mode = Environment.BG_COLOR
	env.background_color = Color(0.12, 0.14, 0.2)
	var world_env := WorldEnvironment.new()
	world_env.environment = env
	add_child(world_env)
	var sun := DirectionalLight3D.new()
	sun.rotation_degrees = Vector3(-50, 30, 0)
	add_child(sun)
	var camera := Camera3D.new()
	camera.position = Vector3(0, 4, 9)
	add_child(camera)
	camera.look_at(Vector3(0, 1, 0))
	for i in 7:
		var cube := MeshInstance3D.new()
		cube.mesh = BoxMesh.new()
		var material := StandardMaterial3D.new()
		material.albedo_color = Color.from_hsv(i / 7.0, 0.7, 0.95)
		cube.material_override = material
		cube.position = Vector3((i - 3) * 1.6, 1, 0)
		add_child(cube)
		_cubes.append(cube)
	var canvas := CanvasLayer.new()
	add_child(canvas)
	_label = Label.new()
	_label.position = Vector2(16, 16)
	_label.add_theme_font_size_override("font_size", 20)
	canvas.add_child(_label)
