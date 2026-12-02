#pragma once

#include <cstdint>
#include <vector>

#include <godot_cpp/variant/string.hpp>

namespace playtrail {

// An H.264 encoder fed with NV12 frames. Every call happens on the same thread
// (the capture reader thread), never on the main or render thread.
class Encoder {
public:
	struct Config {
		int width = 0;
		int height = 0;
		int fps = 30;
		int max_bitrate_kbps = 3000;
		int keyframe_interval_msec = 2000;
	};

	// One encoded picture. A hardware encoder may return it a few frames after
	// its input: it keeps the capture time it was given.
	struct Output {
		std::vector<uint8_t> annex_b; // SPS and PPS before each key frame
		int64_t pts_usec = 0;
		bool keyframe = false;
	};

	virtual ~Encoder() = default;
	virtual godot::String name() const = 0;
	// Cheap check, any thread: is this encoder present on the machine?
	virtual bool is_available(godot::String &r_reason) {
		r_reason = "";
		return true;
	}
	virtual bool open(const Config &p_config, godot::String &r_error) = 0;
	// Encodes one frame; appends to r_outputs the pictures that came out (zero,
	// one or more). Never blocks waiting for the encoder.
	virtual bool encode(const uint8_t *p_nv12, size_t p_row_pitch, int64_t p_pts_usec, std::vector<Output> &r_outputs,
			godot::String &r_error) = 0;
	virtual void close() = 0;
};

#ifdef DEBUG_ENABLED
// Test encoder, without any dependency: key frames made of I_PCM macroblocks
// (raw samples, valid H.264 but large), and P frames where every macroblock is
// skipped (the picture freezes until the next key frame). It only exists to
// test the ring buffer and the MP4 files on machines without a hardware
// encoder; it is never used in a game.
class PcmTestEncoder : public Encoder {
public:
	godot::String name() const override { return "pcm_test"; }
	bool open(const Config &p_config, godot::String &r_error) override;
	bool encode(const uint8_t *p_nv12, size_t p_row_pitch, int64_t p_pts_usec, std::vector<Output> &r_outputs,
			godot::String &r_error) override;
	void close() override {}

private:
	void _write_parameter_sets(std::vector<uint8_t> &r_stream) const;

	Config config;
	int mb_width = 0;
	int mb_height = 0;
	int64_t last_keyframe_usec = INT64_MIN;
	uint32_t frame_num = 0;
	uint32_t idr_pic_id = 0;
};
#endif // DEBUG_ENABLED

} // namespace playtrail
