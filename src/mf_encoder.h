#pragma once

// H.264 encoder through Media Foundation (Windows only), docs/architecture.md §4.1.
// The hardware encoder chosen by Windows (NVIDIA, AMD, Intel) comes first; the
// software encoder shipped with Windows is the fallback. mfplat.dll is loaded
// at run time: on Windows editions without Media Foundation ("N" editions),
// the module is simply unavailable.

#ifdef _WIN32

#include <memory>

#include "encoder.h"

namespace playtrail {

class MfEncoder : public Encoder {
public:
	MfEncoder();
	~MfEncoder() override;

	godot::String name() const override;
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

#endif // _WIN32
