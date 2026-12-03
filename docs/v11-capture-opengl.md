# V11 — Compatibility capture (OpenGL)

The Compatibility renderer has no `RenderingDevice`: capture goes through OpenGL 3.3 (`src/gl_capture.*`, class `GlCapture`), on the render thread, with Godot's context.

## How it works

1. **On the render thread, on each capture:**
   - downscaled copy (`glBlitFramebuffer`) of the viewport texture into our framebuffer at the output size;
   - `glReadPixels` into a *pixel buffer object*, which is asynchronous;
   - placing a fence (`glFenceSync`).

   Godot sees no change: its OpenGL state (bound framebuffers, read buffer, alignment, bound texture and *renderbuffer*, scissor test) is saved before and restored after.
2. **On a later frame**, if the fence has passed (checked with a zero timeout, without waiting), the buffer is mapped for reading.
3. **The reader thread** converts the RGBA pixels to NV12 (BT.709, limited range, integer arithmetic), with the black bars, and passes the frame to the encoder.
4. **The next frame** unmaps the buffer and puts it back into service.

The OpenGL functions are loaded at run time from the current context (GLX or EGL on Linux, `opengl32.dll` on Windows). The few constants needed are declared in `src/gl_api.h`, with no header or library to link.

Only the `opengl3` driver (desktop OpenGL) is accepted; `opengl3_es` and `opengl3_angle` report "unavailable".

## Verified (Godot 4.6.3 and 4.7.2, Mesa llvmpipe under Xvfb)

- **Full pipeline** (`tools/v11/gl_clip.gd`, frozen scene): OpenGL capture, test encoder, MP4. No frames lost, no errors.
- **Orientation and colours.** The last frame of the clip, compared with Godot's screen capture (`get_image()`), gives a **PSNR of 36.7 dB**, against 39.2 dB for Vulkan, where the conversion is done on the GPU in floating point. A first attempt showed that in Compatibility, Godot stores viewport textures top row first: the copy therefore does not flip the image.
- **Without OpenGL** (headless, or another driver): `UNAVAILABLE`, with the reason.

## What could not be measured here

With llvmpipe, OpenGL is rendered by the CPU: the copy and the readback run on the render thread itself. The cost observed, about 3 ms per frame, is therefore that of the software driver, not that of the module. On a real GPU, `glReadPixels` into a *pixel buffer object* returns immediately, and the copy is done by the GPU. **The cost measurement on a real machine is still to be done** before this path can be considered within budget, as for Vulkan.

Other known limitations:

- **Conversion on the CPU.** Converting to NV12 costs about 4 ms per frame on the reader thread (here), i.e. about 12% of a core at 30 fps. A conversion shader on the GPU would remove it; to be decided after the measurement.
- **Viewport size.** Read with `glGetTexLevelParameteriv`, which only exists in desktop OpenGL.
- **Separate render thread.** Not tested with Compatibility.
