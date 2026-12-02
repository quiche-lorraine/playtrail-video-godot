#pragma once

// H.264 helpers: bit writer, Annex B parsing, and the conversion of an access
// unit to the length-prefixed form stored in MP4 files.

#include <cstdint>
#include <memory>
#include <vector>

namespace playtrail {

class BitWriter {
public:
	void bits(uint32_t p_value, int p_count);
	void bit(bool p_value) { bits(p_value ? 1 : 0, 1); }
	void ue(uint32_t p_value); // Exp-Golomb, unsigned
	void se(int32_t p_value); // Exp-Golomb, signed
	void align_zero(); // zero bits up to the next byte
	void trailing(); // rbsp_trailing_bits()
	bool aligned() const { return bit_count == 0; }
	void byte(uint8_t p_value); // only when aligned
	std::vector<uint8_t> &data() { return out; }

private:
	std::vector<uint8_t> out;
	uint32_t current = 0;
	int bit_count = 0;
};

// Wraps an RBSP into a NAL unit with a 4-byte start code, adding emulation
// prevention bytes.
void append_nal(std::vector<uint8_t> &r_stream, int p_ref_idc, int p_type, const std::vector<uint8_t> &p_rbsp);

struct NalView {
	const uint8_t *data = nullptr; // NAL header included, no start code
	size_t size = 0;
	int type() const { return size > 0 ? (data[0] & 0x1f) : -1; }
};

// Splits an Annex B stream (start codes 00 00 01 or 00 00 00 01).
std::vector<NalView> split_annex_b(const uint8_t *p_data, size_t p_size);

// An encoded picture, ready for MP4: NAL units with 4-byte big-endian sizes,
// without SPS and PPS (those go to the avcC box).
struct EncodedSample {
	int64_t pts_usec = 0;
	bool keyframe = false;
	std::vector<uint8_t> avcc;
};

struct ParameterSets {
	std::vector<uint8_t> sps;
	std::vector<uint8_t> pps;
	bool valid() const { return sps.size() >= 4 && !pps.empty(); }
};

// Converts one Annex B access unit. SPS and PPS found in it update r_sets.
std::shared_ptr<EncodedSample> annex_b_to_sample(const std::vector<uint8_t> &p_annex_b, int64_t p_pts_usec, ParameterSets &r_sets);

} // namespace playtrail
