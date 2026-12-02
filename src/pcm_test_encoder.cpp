#include "encoder.h"

#include <algorithm>

#include "h264.h"

namespace playtrail {

namespace {
const int LOG2_MAX_FRAME_NUM = 4; // frame_num on 4 bits
} // namespace

bool PcmTestEncoder::open(const Config &p_config, godot::String &r_error) {
	if (p_config.width < 16 || p_config.height < 16 || (p_config.width & 1) || (p_config.height & 1)) {
		r_error = "invalid size";
		return false;
	}
	config = p_config;
	mb_width = (config.width + 15) / 16;
	mb_height = (config.height + 15) / 16;
	last_keyframe_usec = INT64_MIN;
	frame_num = 0;
	idr_pic_id = 0;
	return true;
}

void PcmTestEncoder::_write_parameter_sets(std::vector<uint8_t> &r_stream) const {
	// SPS: Constrained Baseline, level 4.0, POC type 2 (no B frames).
	BitWriter sps;
	sps.bits(66, 8); // profile_idc: Baseline
	sps.bits(0xC0, 8); // constraint_set0_flag, constraint_set1_flag (Constrained Baseline)
	sps.bits(40, 8); // level_idc
	sps.ue(0); // seq_parameter_set_id
	sps.ue(LOG2_MAX_FRAME_NUM - 4); // log2_max_frame_num_minus4
	sps.ue(2); // pic_order_cnt_type
	sps.ue(1); // max_num_ref_frames
	sps.bit(false); // gaps_in_frame_num_value_allowed_flag
	sps.ue(uint32_t(mb_width - 1));
	sps.ue(uint32_t(mb_height - 1));
	sps.bit(true); // frame_mbs_only_flag
	sps.bit(true); // direct_8x8_inference_flag
	const int crop_right = (mb_width * 16 - config.width) / 2;
	const int crop_bottom = (mb_height * 16 - config.height) / 2;
	const bool crop = crop_right != 0 || crop_bottom != 0;
	sps.bit(crop);
	if (crop) {
		sps.ue(0);
		sps.ue(uint32_t(crop_right));
		sps.ue(0);
		sps.ue(uint32_t(crop_bottom));
	}
	sps.bit(false); // vui_parameters_present_flag
	sps.trailing();
	append_nal(r_stream, 3, 7, sps.data());

	BitWriter pps;
	pps.ue(0); // pic_parameter_set_id
	pps.ue(0); // seq_parameter_set_id
	pps.bit(false); // entropy_coding_mode_flag: CAVLC
	pps.bit(false); // bottom_field_pic_order_in_frame_present_flag
	pps.ue(0); // num_slice_groups_minus1
	pps.ue(0); // num_ref_idx_l0_default_active_minus1
	pps.ue(0); // num_ref_idx_l1_default_active_minus1
	pps.bit(false); // weighted_pred_flag
	pps.bits(0, 2); // weighted_bipred_idc
	pps.se(0); // pic_init_qp_minus26
	pps.se(0); // pic_init_qs_minus26
	pps.se(0); // chroma_qp_index_offset
	pps.bit(true); // deblocking_filter_control_present_flag
	pps.bit(false); // constrained_intra_pred_flag
	pps.bit(false); // redundant_pic_cnt_present_flag
	pps.trailing();
	append_nal(r_stream, 3, 8, pps.data());
}

bool PcmTestEncoder::encode(const uint8_t *p_nv12, size_t p_row_pitch, int64_t p_pts_usec, std::vector<Output> &r_outputs,
		godot::String &r_error) {
	r_outputs.emplace_back();
	Output &output = r_outputs.back();
	output.pts_usec = p_pts_usec;
	std::vector<uint8_t> &r_annex_b = output.annex_b;
	bool &r_keyframe = output.keyframe;
	r_keyframe = last_keyframe_usec == INT64_MIN || p_pts_usec - last_keyframe_usec >= int64_t(config.keyframe_interval_msec) * 1000;
	const uint32_t max_frame_num = 1u << LOG2_MAX_FRAME_NUM;

	if (!r_keyframe) {
		// P slice, every macroblock skipped.
		frame_num = (frame_num + 1) % max_frame_num;
		BitWriter slice;
		slice.ue(0); // first_mb_in_slice
		slice.ue(5); // slice_type: P (all slices)
		slice.ue(0); // pic_parameter_set_id
		slice.bits(frame_num, LOG2_MAX_FRAME_NUM);
		slice.bit(false); // num_ref_idx_active_override_flag
		slice.bit(false); // ref_pic_list_modification_flag_l0
		slice.bit(false); // adaptive_ref_pic_marking_mode_flag
		slice.se(0); // slice_qp_delta
		slice.ue(1); // disable_deblocking_filter_idc
		slice.ue(uint32_t(mb_width * mb_height)); // mb_skip_run: the whole picture
		slice.trailing();
		append_nal(r_annex_b, 2, 1, slice.data());
		return true;
	}

	last_keyframe_usec = p_pts_usec;
	frame_num = 0;
	_write_parameter_sets(r_annex_b);

	BitWriter slice;
	slice.ue(0); // first_mb_in_slice
	slice.ue(7); // slice_type: I (all slices)
	slice.ue(0); // pic_parameter_set_id
	slice.bits(0, LOG2_MAX_FRAME_NUM); // frame_num
	slice.ue(idr_pic_id);
	idr_pic_id = (idr_pic_id + 1) % 2;
	slice.bit(false); // no_output_of_prior_pics_flag
	slice.bit(false); // long_term_reference_flag
	slice.se(0); // slice_qp_delta
	slice.ue(1); // disable_deblocking_filter_idc

	const uint8_t *luma = p_nv12;
	const uint8_t *chroma = p_nv12 + p_row_pitch * size_t(config.height);
	auto sample = [](uint8_t v) { return uint8_t(std::max<int>(v, 1)); }; // avoid 0, as old decoders require
	for (int my = 0; my < mb_height; my++) {
		for (int mx = 0; mx < mb_width; mx++) {
			slice.ue(25); // mb_type: I_PCM
			slice.align_zero(); // pcm_alignment_zero_bit
			for (int y = 0; y < 16; y++) {
				const int sy = std::min(my * 16 + y, config.height - 1);
				for (int x = 0; x < 16; x++) {
					const int sx = std::min(mx * 16 + x, config.width - 1);
					slice.byte(sample(luma[size_t(sy) * p_row_pitch + size_t(sx)]));
				}
			}
			for (int plane = 0; plane < 2; plane++) { // Cb, then Cr
				for (int y = 0; y < 8; y++) {
					const int sy = std::min(my * 8 + y, config.height / 2 - 1);
					for (int x = 0; x < 8; x++) {
						const int sx = std::min(mx * 8 + x, config.width / 2 - 1);
						slice.byte(sample(chroma[size_t(sy) * p_row_pitch + size_t(sx) * 2 + size_t(plane)]));
					}
				}
			}
		}
	}
	slice.trailing();
	append_nal(r_annex_b, 3, 5, slice.data());
	(void)r_error;
	return true;
}

} // namespace playtrail
