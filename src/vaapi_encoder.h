#pragma once

// H.264 encoder through VA-API (Linux only), docs/architecture.md §4.2.
// libva is loaded at run time (libva.so.2, libva-drm.so.2): without it, or
// without an H.264 encoding profile on any render node (/dev/dri/renderD*),
// the module is simply unavailable. Intel (iHD, i965) and AMD (Mesa) drivers
// encode H.264; NVIDIA's VA-API driver only decodes.

#ifdef __linux__

#include <memory>

#include "encoder.h"

namespace playtrail {

class VaapiEncoder : public Encoder {
public:
	VaapiEncoder();
	~VaapiEncoder() override;

	godot::String name() const override { return "vaapi"; }
	bool is_available(godot::String &r_reason) override;
	bool open(const Config &p_config, godot::String &r_error) override;
	bool encode(const uint8_t *p_nv12, size_t p_row_pitch, int64_t p_pts_usec, std::vector<Output> &r_outputs,
			godot::String &r_error) override;
	void close() override;

	struct State;

private:
	std::unique_ptr<State> state;
};

} // namespace playtrail

#endif // __linux__
