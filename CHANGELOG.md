# Changelog

## 0.1.0 (2026-12-02)


### Features

* **api:** add the public API and its state machine
* **bench:** V0 async viewport readback measurements
* **capture:** capture the Compatibility renderer with OpenGL
* **capture:** capture the game on Direct3D 12
* **capture:** production Vulkan capture without start-up hitch
* **capture:** prototype direct GPU capture on Vulkan
* **clips:** add the ring buffer, the MP4 muxer and real clips
* **clips:** add the segment mode
* **demo:** add the clip demo, integration and licence docs
* **encoder:** add the Media Foundation H.264 encoder for Windows
* **encoder:** add the VA-API H.264 encoder for Linux
* **guard:** pause on fps drops, watch the module cost, never block at exit


### Bug Fixes

* **encoder:** ask Media Foundation for a key frame every 2 s


### Performance Improvements

* **capture:** read Direct3D 12 frames back through a copy queue on discrete GPUs
