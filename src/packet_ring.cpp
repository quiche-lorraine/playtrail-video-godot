#include "packet_ring.h"

#include <algorithm>
#include <cstring>

namespace playtrail {

// --- PacketRing --------------------------------------------------------------

void PacketRing::configure(int64_t p_window_usec, size_t p_max_bytes) {
	std::lock_guard<std::mutex> lock(mutex);
	window_usec = p_window_usec;
	max_bytes = p_max_bytes;
}

void PacketRing::clear() {
	std::lock_guard<std::mutex> lock(mutex);
	samples.clear();
	dropped_at.clear();
	sets = ParameterSets();
	total_bytes = 0;
}

void PacketRing::push(std::shared_ptr<EncodedSample> p_sample, const ParameterSets &p_sets) {
	std::lock_guard<std::mutex> lock(mutex);
	if (samples.empty() && !p_sample->keyframe) {
		return; // a clip must start on a key frame
	}
	if (p_sets.valid()) {
		sets = p_sets;
	}
	total_bytes += p_sample->avcc.size();
	samples.push_back(std::move(p_sample));
	_trim();
}

void PacketRing::count_dropped(int64_t p_count) {
	std::lock_guard<std::mutex> lock(mutex);
	const int64_t at = samples.empty() ? 0 : samples.back()->pts_usec;
	for (int64_t i = 0; i < p_count; i++) {
		dropped_at.push_back(at);
	}
}

void PacketRing::_trim() {
	// Drop whole GOPs: the oldest one goes when the next key frame is already
	// older than the window, or when the memory cap is reached.
	const int64_t newest = samples.back()->pts_usec;
	while (samples.size() > 1) {
		auto next_key = std::find_if(samples.begin() + 1, samples.end(), [](const auto &s) { return s->keyframe; });
		if (next_key == samples.end()) {
			break;
		}
		const bool too_old = (*next_key)->pts_usec <= newest - window_usec;
		if (!too_old && total_bytes <= max_bytes) {
			break;
		}
		for (auto it = samples.begin(); it != next_key; ++it) {
			total_bytes -= (*it)->avcc.size();
		}
		samples.erase(samples.begin(), next_key);
	}
	const int64_t oldest = samples.front()->pts_usec;
	while (!dropped_at.empty() && dropped_at.front() < oldest) {
		dropped_at.pop_front();
	}
}

PacketRing::Snapshot PacketRing::snapshot(double p_seconds) const {
	std::lock_guard<std::mutex> lock(mutex);
	Snapshot snap;
	if (samples.empty() || !sets.valid()) {
		return snap;
	}
	snap.sets = sets;
	const int64_t newest = samples.back()->pts_usec;
	const int64_t wanted = p_seconds > 0.0 ? newest - int64_t(p_seconds * 1000000.0) : INT64_MIN;
	size_t start = 0;
	for (size_t i = 0; i < samples.size(); i++) {
		if (samples[i]->keyframe && samples[i]->pts_usec <= wanted) {
			start = i; // the last key frame at or before the wanted start
		}
	}
	snap.samples.assign(samples.begin() + int64_t(start), samples.end());
	const int64_t first = snap.samples.front()->pts_usec;
	snap.dropped_frames = int64_t(std::count_if(dropped_at.begin(), dropped_at.end(), [first](int64_t t) { return t >= first; }));
	return snap;
}

PacketRing::Snapshot PacketRing::snapshot_gops_from(int64_t p_cursor_usec) const {
	std::lock_guard<std::mutex> lock(mutex);
	Snapshot snap;
	if (samples.empty() || !sets.valid()) {
		return snap;
	}
	size_t first = SIZE_MAX;
	size_t last_key = 0;
	for (size_t i = 0; i < samples.size(); i++) {
		if (!samples[i]->keyframe) {
			continue;
		}
		if (first == SIZE_MAX && samples[i]->pts_usec >= p_cursor_usec) {
			first = i;
		}
		last_key = i;
	}
	if (first == SIZE_MAX || last_key <= first) {
		return snap; // no complete GOP after the cursor yet
	}
	snap.sets = sets;
	snap.samples.assign(samples.begin() + int64_t(first), samples.begin() + int64_t(last_key));
	snap.end_pts_usec = samples[last_key]->pts_usec;
	const int64_t begin = snap.samples.front()->pts_usec;
	const int64_t end = snap.end_pts_usec;
	snap.dropped_frames = int64_t(std::count_if(dropped_at.begin(), dropped_at.end(), [=](int64_t t) { return t >= begin && t < end; }));
	return snap;
}

size_t PacketRing::bytes() const {
	std::lock_guard<std::mutex> lock(mutex);
	return total_bytes;
}

// --- Mp4Writer ---------------------------------------------------------------

namespace {

class Box {
public:
	explicit Box(std::vector<uint8_t> &r_out, const char *p_type) :
			out(r_out), start(r_out.size()) {
		u32(0);
		out.insert(out.end(), p_type, p_type + 4);
	}
	~Box() {
		const uint32_t size = uint32_t(out.size() - start);
		out[start] = uint8_t(size >> 24);
		out[start + 1] = uint8_t(size >> 16);
		out[start + 2] = uint8_t(size >> 8);
		out[start + 3] = uint8_t(size);
	}
	void u8(uint8_t v) { out.push_back(v); }
	void u16(uint16_t v) { out.insert(out.end(), { uint8_t(v >> 8), uint8_t(v) }); }
	void u32(uint32_t v) { out.insert(out.end(), { uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v) }); }
	void zeros(size_t n) { out.insert(out.end(), n, 0); }
	void bytes(const uint8_t *p, size_t n) { out.insert(out.end(), p, p + n); }
	void fourcc(const char *p) { out.insert(out.end(), p, p + 4); }
	void full(uint8_t version, uint32_t flags) {
		u8(version);
		out.insert(out.end(), { uint8_t(flags >> 16), uint8_t(flags >> 8), uint8_t(flags) });
	}
	void matrix() {
		const uint32_t m[9] = { 0x00010000, 0, 0, 0, 0x00010000, 0, 0, 0, 0x40000000 };
		for (uint32_t v : m) {
			u32(v);
		}
	}

private:
	std::vector<uint8_t> &out;
	size_t start;
};

const uint32_t MEDIA_TIMESCALE = 90000;
const uint32_t MOVIE_TIMESCALE = 1000;

void write_moov(std::vector<uint8_t> &out, const PacketRing::Snapshot &s, int w, int h, const std::vector<uint32_t> &deltas,
		uint64_t media_duration, uint32_t chunk_offset) {
	const uint32_t movie_duration = uint32_t(media_duration * MOVIE_TIMESCALE / MEDIA_TIMESCALE);
	Box moov(out, "moov");
	{
		Box mvhd(out, "mvhd");
		mvhd.full(0, 0);
		mvhd.u32(0);
		mvhd.u32(0);
		mvhd.u32(MOVIE_TIMESCALE);
		mvhd.u32(movie_duration);
		mvhd.u32(0x00010000); // rate
		mvhd.u16(0x0100); // volume
		mvhd.zeros(10);
		mvhd.matrix();
		mvhd.zeros(24);
		mvhd.u32(2); // next_track_ID
	}
	Box trak(out, "trak");
	{
		Box tkhd(out, "tkhd");
		tkhd.full(0, 3); // enabled, in movie
		tkhd.u32(0);
		tkhd.u32(0);
		tkhd.u32(1); // track_ID
		tkhd.u32(0);
		tkhd.u32(movie_duration);
		tkhd.zeros(8);
		tkhd.u16(0); // layer
		tkhd.u16(0); // alternate_group
		tkhd.u16(0); // volume
		tkhd.u16(0);
		tkhd.matrix();
		tkhd.u32(uint32_t(w) << 16);
		tkhd.u32(uint32_t(h) << 16);
	}
	Box mdia(out, "mdia");
	{
		Box mdhd(out, "mdhd");
		mdhd.full(0, 0);
		mdhd.u32(0);
		mdhd.u32(0);
		mdhd.u32(MEDIA_TIMESCALE);
		mdhd.u32(uint32_t(media_duration));
		mdhd.u16(0x55C4); // "und"
		mdhd.u16(0);
	}
	{
		Box hdlr(out, "hdlr");
		hdlr.full(0, 0);
		hdlr.u32(0);
		hdlr.fourcc("vide");
		hdlr.zeros(12);
		const char name[] = "VideoHandler";
		hdlr.bytes(reinterpret_cast<const uint8_t *>(name), sizeof(name));
	}
	Box minf(out, "minf");
	{
		Box vmhd(out, "vmhd");
		vmhd.full(0, 1);
		vmhd.zeros(8);
	}
	{
		Box dinf(out, "dinf");
		Box dref(out, "dref");
		dref.full(0, 0);
		dref.u32(1);
		Box url(out, "url ");
		url.full(0, 1); // media in the same file
	}
	Box stbl(out, "stbl");
	{
		Box stsd(out, "stsd");
		stsd.full(0, 0);
		stsd.u32(1);
		Box avc1(out, "avc1");
		avc1.zeros(6);
		avc1.u16(1); // data_reference_index
		avc1.zeros(16);
		avc1.u16(uint16_t(w));
		avc1.u16(uint16_t(h));
		avc1.u32(0x00480000); // 72 dpi
		avc1.u32(0x00480000);
		avc1.u32(0);
		avc1.u16(1); // frame_count
		avc1.zeros(32); // compressorname
		avc1.u16(0x0018); // depth
		avc1.u16(0xFFFF); // pre_defined = -1
		Box avcc(out, "avcC");
		avcc.u8(1); // configurationVersion
		avcc.u8(s.sets.sps[1]); // profile
		avcc.u8(s.sets.sps[2]); // compatibility
		avcc.u8(s.sets.sps[3]); // level
		avcc.u8(0xFF); // 4-byte NAL sizes
		avcc.u8(0xE1); // one SPS
		avcc.u16(uint16_t(s.sets.sps.size()));
		avcc.bytes(s.sets.sps.data(), s.sets.sps.size());
		avcc.u8(1); // one PPS
		avcc.u16(uint16_t(s.sets.pps.size()));
		avcc.bytes(s.sets.pps.data(), s.sets.pps.size());
	}
	{
		// Sample durations, run-length coded.
		std::vector<std::pair<uint32_t, uint32_t>> runs;
		for (uint32_t d : deltas) {
			if (!runs.empty() && runs.back().second == d) {
				runs.back().first++;
			} else {
				runs.push_back({ 1, d });
			}
		}
		Box stts(out, "stts");
		stts.full(0, 0);
		stts.u32(uint32_t(runs.size()));
		for (const auto &r : runs) {
			stts.u32(r.first);
			stts.u32(r.second);
		}
	}
	{
		Box stss(out, "stss");
		stss.full(0, 0);
		uint32_t count = 0;
		for (const auto &sample : s.samples) {
			count += sample->keyframe ? 1 : 0;
		}
		stss.u32(count);
		for (size_t i = 0; i < s.samples.size(); i++) {
			if (s.samples[i]->keyframe) {
				stss.u32(uint32_t(i + 1));
			}
		}
	}
	{
		Box stsc(out, "stsc");
		stsc.full(0, 0);
		stsc.u32(1);
		stsc.u32(1); // first_chunk
		stsc.u32(uint32_t(s.samples.size())); // samples_per_chunk: everything in one chunk
		stsc.u32(1);
	}
	{
		Box stsz(out, "stsz");
		stsz.full(0, 0);
		stsz.u32(0);
		stsz.u32(uint32_t(s.samples.size()));
		for (const auto &sample : s.samples) {
			stsz.u32(uint32_t(sample->avcc.size()));
		}
	}
	{
		Box stco(out, "stco");
		stco.full(0, 0);
		stco.u32(1);
		stco.u32(chunk_offset);
	}
}

} // namespace

bool Mp4Writer::build(const PacketRing::Snapshot &p_snapshot, int p_width, int p_height, int p_fps, std::vector<uint8_t> &r_file,
		double &r_duration) {
	if (p_snapshot.samples.empty() || !p_snapshot.sets.valid()) {
		return false;
	}
	// Durations from the capture times; the last frame lasts one nominal period.
	const size_t n = p_snapshot.samples.size();
	std::vector<uint32_t> deltas(n);
	const uint32_t nominal = MEDIA_TIMESCALE / uint32_t(std::max(1, p_fps));
	uint64_t media_duration = 0;
	for (size_t i = 0; i < n; i++) {
		uint32_t d = nominal;
		const int64_t next = i + 1 < n ? p_snapshot.samples[i + 1]->pts_usec : p_snapshot.end_pts_usec;
		if (next > p_snapshot.samples[i]->pts_usec) {
			const int64_t usec = next - p_snapshot.samples[i]->pts_usec;
			d = uint32_t(std::max<int64_t>(1, usec * MEDIA_TIMESCALE / 1000000));
		}
		deltas[i] = d;
		media_duration += d;
	}
	uint64_t mdat_payload = 0;
	for (const auto &sample : p_snapshot.samples) {
		mdat_payload += sample->avcc.size();
	}
	if (mdat_payload + 1024 * 1024 >= 0xFFFFFFFFull) {
		return false; // 32-bit offsets only: a clip is far smaller than 4 GB
	}

	r_file.clear();
	{
		Box ftyp(r_file, "ftyp");
		ftyp.fourcc("isom");
		ftyp.u32(0x200);
		ftyp.fourcc("isom");
		ftyp.fourcc("iso2");
		ftyp.fourcc("avc1");
		ftyp.fourcc("mp41");
	}
	// The moov size does not depend on the offset value: write it once to
	// measure it, then again with the real offset.
	const size_t ftyp_size = r_file.size();
	std::vector<uint8_t> moov;
	write_moov(moov, p_snapshot, p_width, p_height, deltas, media_duration, 0);
	const uint32_t chunk_offset = uint32_t(ftyp_size + moov.size() + 8);
	moov.clear();
	write_moov(moov, p_snapshot, p_width, p_height, deltas, media_duration, chunk_offset);
	r_file.insert(r_file.end(), moov.begin(), moov.end());

	const uint32_t mdat_size = uint32_t(mdat_payload + 8);
	r_file.insert(r_file.end(), { uint8_t(mdat_size >> 24), uint8_t(mdat_size >> 16), uint8_t(mdat_size >> 8), uint8_t(mdat_size), 'm', 'd', 'a', 't' });
	r_file.reserve(r_file.size() + size_t(mdat_payload));
	for (const auto &sample : p_snapshot.samples) {
		r_file.insert(r_file.end(), sample->avcc.begin(), sample->avcc.end());
	}
	r_duration = double(media_duration) / MEDIA_TIMESCALE;
	return true;
}

} // namespace playtrail
