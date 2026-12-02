extends Node3D
## V0 benchmark: main-thread cost of an asynchronous viewport readback
## (RenderingDevice.texture_get_data_async) at 720p, Forward+ renderer.
##
## The run alternates OFF and ON phases (A/B) so that drift cancels out.
## For every frame it records, on the main thread:
##   - process_us : wall time of this node's _process (scene workload, same in both phases)
##   - req_us     : wall time of the texture_get_data_async() call
##   - cb_us      : wall time spent inside our readback callback(s)
##   - draw_us    : wall time between RenderingServer.frame_pre_draw and frame_post_draw.
##                  The engine copies the staging buffer into a PackedByteArray and calls
##                  our callback inside this window (RenderingDevice::_stall_for_frame).
##   - busy_us    : wall time from the start of _process to frame_post_draw
##
## User arguments (after `--`):
##   --capture-hz=30      capture rate (frames per second requested)
##   --mode=handoff       handoff: a worker thread keeps each frame ~encode_ms (realistic);
##                        discard: the callback drops the buffer immediately (lower bound)
##                        gpucopy: control run, GPU-only texture_copy with no readback (isolates the
##                        CPU-side readback cost on software GPUs, where GPU work runs on the CPU)
##                        gpudirect: direct GPU capture by the extension (NV12 compute shader into
##                        host-visible images), through the public start()/stop() with the internal
##                        capture-only backend; its own timings come from the extension
##                        render: render the scene only (other scripts drive the capture);
##                        works with every renderer, Compatibility included
##   --encode-ms=20       how long the simulated encoder keeps a frame (handoff mode)
##   --phase-s=10         length of each measured phase, in seconds
##   --warmup-s=2         ignored seconds at the start of each phase
##   --cycles=3           number of OFF+ON cycles
##   --max-fps=60         game frame cap (Engine.max_fps), 0 = uncapped
##   --objects=300        number of animated meshes in the scene
##   --out=<path>         CSV output (default user://v0_frames.csv)
##   --label=<text>       free text written into the summary
##   --scene=full         full: sky, glow, shadows; light: clear colour, no post-process,
##                        no shadows (for slow/software GPUs, keeps fence waits out of draw_us)
##   --cpu-load-ms=0      busy-wait in _process to emulate game logic (identical in both phases)
##   --resize-mid=WxH     resize the window to WxH in the middle of the last phase (letterbox check)
##   --static=1           freeze the scene, so the captured frame can be compared with Godot's own
##                        screenshot (PSNR written as "psnr_db" in the JSON summary, gpudirect mode)

const PHASE_OFF := 0
const PHASE_ON := 1

var capture_hz := 30.0
var mode := "handoff"
var encode_ms := 20
var phase_s := 10.0
var warmup_s := 2.0
var cycles := 3
var max_fps := 60
var object_count := 300
var out_path := "user://v0_frames.csv"
var label := ""
var scene_kind := "full"
var cpu_load_ms := 0.0
var resize_mid := Vector2i.ZERO
var static_scene := false
var _psnr_db := -1.0
var _resized := false

var _rd: RenderingDevice
var _tex_rd := RID()
var _tex_size := Vector2i.ZERO
var _tex_format := -1
var _copy_dst := RID()

var _phase := PHASE_OFF
var _phase_index := 0
var _phase_started_us := 0
var _capture_accum := 0.0

# Current frame record.
var _f_process_start := 0
var _f_process_us := 0
var _f_req_us := 0
var _f_cb_us := 0
var _f_callbacks := 0
var _f_requests := 0
var _f_pre_draw := 0

var _rows: PackedStringArray = []
var _bytes_received := 0
var _frames_received := 0
var _first_frame_saved := false
var _requests_total := 0
var _request_errors := 0
var _finished := false
var _video: Object = null
var _gpudirect_stats: Array[Dictionary] = []

# Simulated encoder thread (handoff mode).
var _worker: Thread
var _queue: Array[PackedByteArray] = []
var _queue_mutex := Mutex.new()
var _queue_sem := Semaphore.new()
var _worker_quit := false
var _worker_dropped := 0

var _objects: Array[Node3D] = []
var _camera: Camera3D
var _t := 0.0


func _ready() -> void:
	process_priority = -1000
	_parse_args()
	Engine.max_fps = max_fps
	_build_scene()
	_rd = RenderingServer.get_rendering_device()
	if _rd == null and mode != "render":
		push_error("V0: no RenderingDevice (Compatibility renderer or headless). Forward+ required.")
		get_tree().quit(2)
		return
	RenderingServer.frame_pre_draw.connect(_on_frame_pre_draw)
	RenderingServer.frame_post_draw.connect(_on_frame_post_draw)
	if mode == "gpudirect":
		if not Engine.has_singleton("PlaytrailVideo"):
			push_error("V0: gpudirect needs the extension (addons/playtrail_video).")
			get_tree().quit(6)
			return
		_video = Engine.get_singleton("PlaytrailVideo")
		_video._test_use_capture_backend()
	if mode == "handoff":
		_worker = Thread.new()
		_worker.start(_worker_loop)
	_rows.append("phase_index,phase,in_warmup,process_us,req_us,cb_us,callbacks,requests,draw_us,busy_us")
	_phase_started_us = Time.get_ticks_usec()
	print("V0: Godot %s, renderer=%s, adapter=%s, mode=%s, capture_hz=%.1f, max_fps=%d, objects=%d" % [
		Engine.get_version_info().string,
		ProjectSettings.get_setting("rendering/renderer/rendering_method"),
		RenderingServer.get_video_adapter_name(),
		mode, capture_hz, max_fps, object_count])


func _parse_args() -> void:
	for arg in OS.get_cmdline_user_args():
		if not arg.begins_with("--") or not arg.contains("="):
			continue
		var kv := arg.substr(2).split("=", true, 1)
		match kv[0]:
			"capture-hz": capture_hz = kv[1].to_float()
			"mode": mode = kv[1]
			"encode-ms": encode_ms = kv[1].to_int()
			"phase-s": phase_s = kv[1].to_float()
			"warmup-s": warmup_s = kv[1].to_float()
			"cycles": cycles = kv[1].to_int()
			"max-fps": max_fps = kv[1].to_int()
			"objects": object_count = kv[1].to_int()
			"out": out_path = kv[1]
			"label": label = kv[1]
			"scene": scene_kind = kv[1]
			"cpu-load-ms": cpu_load_ms = kv[1].to_float()
			"static": static_scene = kv[1] == "1"
			"resize-mid":
				var wh := kv[1].split("x")
				resize_mid = Vector2i(wh[0].to_int(), wh[1].to_int())


func _build_scene() -> void:
	var full := scene_kind == "full"
	var env := Environment.new()
	if full:
		var sky := Sky.new()
		sky.sky_material = ProceduralSkyMaterial.new()
		env.background_mode = Environment.BG_SKY
		env.sky = sky
		env.tonemap_mode = Environment.TONE_MAPPER_FILMIC
		env.glow_enabled = true
	else:
		env.background_mode = Environment.BG_COLOR
		env.background_color = Color(0.25, 0.3, 0.4)
	var world_env := WorldEnvironment.new()
	world_env.environment = env
	add_child(world_env)

	var sun := DirectionalLight3D.new()
	sun.rotation_degrees = Vector3(-50, 30, 0)
	sun.shadow_enabled = full
	add_child(sun)

	var ground := MeshInstance3D.new()
	var plane := PlaneMesh.new()
	plane.size = Vector2(80, 80)
	ground.mesh = plane
	add_child(ground)

	var meshes: Array[Mesh] = [BoxMesh.new(), SphereMesh.new(), CylinderMesh.new(), TorusMesh.new()]
	var side := int(ceil(sqrt(object_count)))
	for i in object_count:
		var mi := MeshInstance3D.new()
		mi.mesh = meshes[i % meshes.size()]
		var mat := StandardMaterial3D.new()
		mat.albedo_color = Color.from_hsv(float(i) / object_count, 0.7, 0.9)
		mat.roughness = 0.4
		mi.material_override = mat
		mi.position = Vector3((i % side - side / 2.0) * 2.2, 1.0 + (i % 3), (i / side - side / 2.0) * 2.2)
		add_child(mi)
		_objects.append(mi)

	_camera = Camera3D.new()
	add_child(_camera)


func _process(delta: float) -> void:
	_f_process_start = Time.get_ticks_usec()

	# Scene workload: identical in OFF and ON phases.
	if not static_scene:
		_t += delta
	_camera.position = Vector3(sin(_t * 0.2) * 30.0, 14.0, cos(_t * 0.2) * 30.0)
	_camera.look_at(Vector3.ZERO)
	for i in _objects.size():
		_objects[i].rotation = Vector3(_t + i * 0.1, _t * 0.7 + i, 0.0)

	if cpu_load_ms > 0.0:
		var until := Time.get_ticks_usec() + int(cpu_load_ms * 1000.0)
		while Time.get_ticks_usec() < until:
			pass

	_advance_phase()
	if _finished:
		return
	if resize_mid != Vector2i.ZERO and not _resized and _phase_index == cycles * 2 - 1 \
			and Time.get_ticks_usec() - _phase_started_us > int((warmup_s + phase_s / 2.0) * 1_000_000.0):
		_resized = true
		get_window().size = resize_mid
		print("V0: window resized to %s" % resize_mid)

	if _phase == PHASE_ON and mode != "gpudirect" and mode != "render":
		_capture_accum += delta
		var period := 1.0 / capture_hz
		if _capture_accum >= period:
			_capture_accum = fmod(_capture_accum, period)
			_request_capture()

	_f_process_us = Time.get_ticks_usec() - _f_process_start


func _request_capture() -> void:
	if not _tex_rd.is_valid():
		var vp_tex_rid := get_viewport().get_texture().get_rid()
		_tex_rd = RenderingServer.texture_get_rd_texture(vp_tex_rid)
		if not _tex_rd.is_valid():
			push_error("V0: viewport texture has no RD texture.")
			get_tree().quit(3)
			return
		var fmt := _rd.texture_get_format(_tex_rd)
		_tex_size = Vector2i(fmt.width, fmt.height)
		_tex_format = fmt.format
		print("V0: capture texture %dx%d, RD format %d" % [_tex_size.x, _tex_size.y, _tex_format])
	if mode == "gpucopy" and not _copy_dst.is_valid():
		var dst_fmt := RDTextureFormat.new()
		dst_fmt.format = _tex_format
		dst_fmt.width = _tex_size.x
		dst_fmt.height = _tex_size.y
		dst_fmt.usage_bits = RenderingDevice.TEXTURE_USAGE_CAN_COPY_TO_BIT | RenderingDevice.TEXTURE_USAGE_CAN_COPY_FROM_BIT | RenderingDevice.TEXTURE_USAGE_SAMPLING_BIT
		_copy_dst = _rd.texture_create(dst_fmt, RDTextureView.new())
		print("V0: gpucopy destination texture valid=%s" % _copy_dst.is_valid())
	var t0 := Time.get_ticks_usec()
	var err := OK
	if mode == "gpucopy":
		err = _rd.texture_copy(_tex_rd, _copy_dst, Vector3.ZERO, Vector3.ZERO,
				Vector3(_tex_size.x, _tex_size.y, 1), 0, 0, 0, 0)
	else:
		err = _rd.texture_get_data_async(_tex_rd, 0, _on_frame_data)
	_f_req_us += Time.get_ticks_usec() - t0
	_f_requests += 1
	_requests_total += 1
	if err != OK:
		_request_errors += 1
		if _request_errors == 1:
			push_error("V0: capture request failed: %s" % error_string(err))


func _on_frame_data(data: PackedByteArray) -> void:
	var t0 := Time.get_ticks_usec()
	_bytes_received += data.size()
	_frames_received += 1
	if mode == "handoff":
		_queue_mutex.lock()
		if _queue.size() < 4:
			_queue.push_back(data) # keeps a reference: the engine must copy-on-write next time
		else:
			_worker_dropped += 1
		_queue_mutex.unlock()
		_queue_sem.post()
	_f_cb_us += Time.get_ticks_usec() - t0
	_f_callbacks += 1
	if not _first_frame_saved:
		_first_frame_saved = true
		_save_sample.call_deferred(data)


func _save_sample(data: PackedByteArray) -> void:
	if _tex_format != RenderingDevice.DATA_FORMAT_R8G8B8A8_UNORM and _tex_format != RenderingDevice.DATA_FORMAT_R8G8B8A8_SRGB:
		print("V0: sample not saved (format %d)" % _tex_format)
		return
	var img := Image.create_from_data(_tex_size.x, _tex_size.y, false, Image.FORMAT_RGBA8, data)
	var path := out_path.get_base_dir().path_join("v0_sample.png")
	img.save_png(path)
	print("V0: sample frame saved to %s" % ProjectSettings.globalize_path(path))


func _worker_loop() -> void:
	while true:
		_queue_sem.wait()
		_queue_mutex.lock()
		if _worker_quit:
			_queue_mutex.unlock()
			return
		var item: PackedByteArray = _queue.pop_front() if not _queue.is_empty() else PackedByteArray()
		_queue_mutex.unlock()
		if item.is_empty():
			continue
		# Simulated encode: hold the frame like a real encoder would.
		OS.delay_usec(encode_ms * 1000)
		item = PackedByteArray()


func _on_frame_pre_draw() -> void:
	_f_pre_draw = Time.get_ticks_usec()


func _on_frame_post_draw() -> void:
	var now := Time.get_ticks_usec()
	if _f_process_start == 0:
		return
	var in_warmup := (now - _phase_started_us) < int(warmup_s * 1_000_000.0)
	_rows.append("%d,%d,%d,%d,%d,%d,%d,%d,%d,%d" % [
		_phase_index, _phase, 1 if in_warmup else 0, _f_process_us, _f_req_us, _f_cb_us,
		_f_callbacks, _f_requests, now - _f_pre_draw, now - _f_process_start])
	_f_req_us = 0
	_f_cb_us = 0
	_f_callbacks = 0
	_f_requests = 0


func _advance_phase() -> void:
	var elapsed := Time.get_ticks_usec() - _phase_started_us
	if elapsed < int((phase_s + warmup_s) * 1_000_000.0):
		return
	_phase_index += 1
	if mode == "gpudirect" and _phase == PHASE_ON:
		_gpudirect_stats.append(_video._test_get_backend_stats())
		_video.stop()
	if _phase_index >= cycles * 2:
		_finish()
		return
	_phase = PHASE_ON if _phase_index % 2 == 1 else PHASE_OFF
	if mode == "gpudirect" and _phase == PHASE_ON:
		var err: Error = _video.start({"required_feature": "", "allow_in_editor": true, "fps": int(capture_hz), "height": 720})
		if err != OK:
			push_error("V0: start() failed: %s (%s)" % [error_string(err), _video.get_status_reason()])
	_phase_started_us = Time.get_ticks_usec()
	_capture_accum = 0.0


func _finish() -> void:
	_finished = true
	set_process(false)
	if _copy_dst.is_valid():
		# Proof that the control copies really happened: save the destination once.
		var copied := _rd.texture_get_data(_copy_dst, 0)
		if copied.size() == _tex_size.x * _tex_size.y * 4:
			var img := Image.create_from_data(_tex_size.x, _tex_size.y, false, Image.FORMAT_RGBA8, copied)
			img.save_png(out_path.get_base_dir().path_join("v0_gpucopy_sample.png"))
		_rd.free_rid(_copy_dst)
	if _video != null:
		var img: Image = _video._test_get_last_frame()
		if img != null:
			img.save_png(out_path.get_base_dir().path_join("v2_gpudirect_sample.png"))
			if static_scene:
				_psnr_db = _compare_with_screenshot(img)
				print("V0: PSNR against Godot's screenshot: %.2f dB" % _psnr_db)
	RenderingServer.frame_post_draw.disconnect(_on_frame_post_draw)
	if _worker:
		_queue_mutex.lock()
		_worker_quit = true
		_queue_mutex.unlock()
		_queue_sem.post()
		_worker.wait_to_finish()
	DirAccess.make_dir_recursive_absolute(out_path.get_base_dir())
	var f := FileAccess.open(out_path, FileAccess.WRITE)
	if f == null:
		push_error("V0: cannot write %s" % out_path)
		get_tree().quit(5)
		return
	f.store_string("\n".join(_rows) + "\n")
	f.close()
	var meta := {
		"godot": Engine.get_version_info().string,
		"adapter": RenderingServer.get_video_adapter_name(),
		"vendor": RenderingServer.get_video_adapter_vendor(),
		"driver": RenderingServer.get_video_adapter_api_version(),
		"cpu": OS.get_processor_name(),
		"cpu_count": OS.get_processor_count(),
		"os": OS.get_name() + " " + OS.get_version(),
		"mode": mode,
		"encode_ms": encode_ms,
		"capture_hz": capture_hz,
		"max_fps": max_fps,
		"objects": object_count,
		"texture": [_tex_size.x, _tex_size.y],
		"texture_format": _tex_format,
		"requests": _requests_total,
		"request_errors": _request_errors,
		"frames_received": _frames_received,
		"bytes_received": _bytes_received,
		"worker_dropped": _worker_dropped,
		"memcpy_3_7mb_us": _measure_memcpy(),
		"label": label,
		"scene": scene_kind,
		"cpu_load_ms": cpu_load_ms,
		"thread_model": ProjectSettings.get_setting("rendering/driver/threads/thread_model"),
		"gpudirect": _gpudirect_stats,
		"psnr_db": _psnr_db,
	}
	var mf := FileAccess.open(out_path.get_basename() + ".json", FileAccess.WRITE)
	mf.store_string(JSON.stringify(meta, "  "))
	mf.close()
	print("V0: done, %d frames written to %s" % [_rows.size() - 1, ProjectSettings.globalize_path(out_path)])
	get_tree().quit(0)


## Reference point: median time of a plain 1280x720x4 byte copy on this CPU.
func _measure_memcpy() -> float:
	var src := PackedByteArray()
	src.resize(1280 * 720 * 4)
	src.fill(7)
	var samples: Array[int] = []
	for i in 60:
		var t0 := Time.get_ticks_usec()
		var copy := src.duplicate()
		copy[0] = i # force the copy to be materialised
		samples.append(Time.get_ticks_usec() - t0)
	samples.sort()
	return samples[samples.size() / 2]


## PSNR (dB) between the captured frame (NV12 converted back to RGB) and the
## viewport as Godot reads it, scaled to the same size. Static scene only.
func _compare_with_screenshot(captured: Image) -> float:
	var reference := get_viewport().get_texture().get_image()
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
