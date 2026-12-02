#pragma once

#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

#include "h264.h"

namespace playtrail {

// The last seconds of encoded video, kept as whole GOPs so that any clip can
// start on a key frame. Written by the encoder thread, read by the writer
// thread; the lock is only held to push or to copy shared pointers.
class PacketRing {
public:
	struct Snapshot {
		ParameterSets sets;
		std::vector<std::shared_ptr<EncodedSample>> samples;
		int64_t dropped_frames = 0;
		int64_t end_pts_usec = 0; // segments: pts of the key frame that follows
	};

	void configure(int64_t p_window_usec, size_t p_max_bytes);
	void clear();
	void push(std::shared_ptr<EncodedSample> p_sample, const ParameterSets &p_sets);
	void count_dropped(int64_t p_count = 1);
	// The samples of the last p_seconds (0 = everything), from the key frame at
	// or before the wanted start. Empty if there is no key frame yet.
	Snapshot snapshot(double p_seconds) const;
	// Segments: the complete GOPs from the first key frame at or after
	// p_cursor_usec (or the oldest one if the cursor was evicted) up to, not
	// including, the last key frame. Empty if no GOP is complete yet.
	Snapshot snapshot_gops_from(int64_t p_cursor_usec) const;
	size_t bytes() const;

private:
	void _trim();

	mutable std::mutex mutex;
	std::deque<std::shared_ptr<EncodedSample>> samples;
	std::deque<int64_t> dropped_at; // pts of dropped frames, for clip metadata
	ParameterSets sets;
	int64_t window_usec = 30 * 1000000LL;
	size_t max_bytes = 64 * 1024 * 1024;
	size_t total_bytes = 0;
};

// Writes an MP4 file (ISO BMFF, one H.264 track, "moov" before "mdat" so that
// it plays while downloading) from a snapshot.
class Mp4Writer {
public:
	// The whole file, built in memory: a clip is a few megabytes. The caller
	// writes it to disk by chunks.
	// The last frame lasts until p_snapshot.end_pts_usec when it is set
	// (segments, so that they join exactly), one nominal period otherwise.
	static bool build(const PacketRing::Snapshot &p_snapshot, int p_width, int p_height, int p_fps, std::vector<uint8_t> &r_file,
			double &r_duration);
};

} // namespace playtrail
