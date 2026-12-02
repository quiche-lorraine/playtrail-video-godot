#include "h264.h"

namespace playtrail {

void BitWriter::bits(uint32_t p_value, int p_count) {
	for (int i = p_count - 1; i >= 0; i--) {
		current = (current << 1) | ((p_value >> i) & 1u);
		bit_count++;
		if (bit_count == 8) {
			out.push_back(uint8_t(current));
			current = 0;
			bit_count = 0;
		}
	}
}

void BitWriter::ue(uint32_t p_value) {
	const uint64_t v = uint64_t(p_value) + 1;
	int length = 0;
	while ((v >> length) > 1) {
		length++;
	}
	bits(0, length);
	bits(uint32_t(v), length + 1);
}

void BitWriter::se(int32_t p_value) {
	ue(p_value > 0 ? uint32_t(2 * p_value - 1) : uint32_t(-2 * int64_t(p_value)));
}

void BitWriter::align_zero() {
	while (bit_count != 0) {
		bits(0, 1);
	}
}

void BitWriter::trailing() {
	bits(1, 1);
	align_zero();
}

void BitWriter::byte(uint8_t p_value) {
	out.push_back(p_value);
}

void append_nal(std::vector<uint8_t> &r_stream, int p_ref_idc, int p_type, const std::vector<uint8_t> &p_rbsp) {
	r_stream.insert(r_stream.end(), { 0, 0, 0, 1 });
	r_stream.push_back(uint8_t(((p_ref_idc & 3) << 5) | (p_type & 0x1f)));
	int zeros = 0;
	for (uint8_t b : p_rbsp) {
		if (zeros >= 2 && b <= 3) {
			r_stream.push_back(3); // emulation prevention
			zeros = 0;
		}
		r_stream.push_back(b);
		zeros = (b == 0) ? zeros + 1 : 0;
	}
}

std::vector<NalView> split_annex_b(const uint8_t *p_data, size_t p_size) {
	std::vector<NalView> nals;
	size_t i = 0;
	size_t start = SIZE_MAX;
	while (i + 2 < p_size) {
		if (p_data[i] == 0 && p_data[i + 1] == 0 && p_data[i + 2] == 1) {
			if (start != SIZE_MAX) {
				size_t end = i;
				while (end > start && p_data[end - 1] == 0) {
					end--; // trailing zeros belong to the next start code
				}
				nals.push_back({ p_data + start, end - start });
			}
			i += 3;
			start = i;
		} else {
			i++;
		}
	}
	if (start != SIZE_MAX && start < p_size) {
		nals.push_back({ p_data + start, p_size - start });
	}
	return nals;
}

std::shared_ptr<EncodedSample> annex_b_to_sample(const std::vector<uint8_t> &p_annex_b, int64_t p_pts_usec, ParameterSets &r_sets) {
	auto sample = std::make_shared<EncodedSample>();
	sample->pts_usec = p_pts_usec;
	for (const NalView &nal : split_annex_b(p_annex_b.data(), p_annex_b.size())) {
		const int type = nal.type();
		if (type == 7) {
			r_sets.sps.assign(nal.data, nal.data + nal.size);
			continue;
		}
		if (type == 8) {
			r_sets.pps.assign(nal.data, nal.data + nal.size);
			continue;
		}
		if (type == 9) {
			continue; // access unit delimiters are not needed in MP4
		}
		if (type == 5) {
			sample->keyframe = true;
		}
		const uint32_t n = uint32_t(nal.size);
		sample->avcc.insert(sample->avcc.end(), { uint8_t(n >> 24), uint8_t(n >> 16), uint8_t(n >> 8), uint8_t(n) });
		sample->avcc.insert(sample->avcc.end(), nal.data, nal.data + nal.size);
	}
	return sample;
}

} // namespace playtrail
