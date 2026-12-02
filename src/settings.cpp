#include "settings.h"

#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/variant.hpp>

using namespace godot;

namespace playtrail {

namespace {

void add_note(String &r_notes, const String &p_note) {
	r_notes += (r_notes.is_empty() ? "" : "; ") + p_note;
}

bool is_number(const Variant &p_value) {
	return p_value.get_type() == Variant::INT || p_value.get_type() == Variant::FLOAT;
}

void read_int(const Dictionary &p_settings, const char *p_key, int p_min, int p_max, int &r_value, String &r_notes) {
	if (!p_settings.has(p_key)) {
		return;
	}
	const Variant value = p_settings[p_key];
	if (!is_number(value)) {
		add_note(r_notes, String(p_key) + " ignored (not a number)");
		return;
	}
	const int64_t v = int64_t(double(value) + (double(value) >= 0 ? 0.5 : -0.5));
	if (v < p_min || v > p_max) {
		r_value = int(v < p_min ? p_min : p_max);
		add_note(r_notes, String(p_key) + " clamped to " + String::num_int64(r_value));
	} else {
		r_value = int(v);
	}
}

} // namespace

RecorderSettings RecorderSettings::from_dictionary(const Dictionary &p_settings, String &r_notes) {
	RecorderSettings s;
	r_notes = "";

	read_int(p_settings, "height", 240, 1080, s.height, r_notes);
	s.height &= ~1;
	read_int(p_settings, "fps", 10, 60, s.fps, r_notes);
	read_int(p_settings, "max_bitrate_kbps", 500, 8000, s.max_bitrate_kbps, r_notes);
	read_int(p_settings, "buffer_seconds", 5, 120, s.buffer_seconds, r_notes);
	read_int(p_settings, "segment_seconds", 0, 60, s.segment_seconds, r_notes);
	if (s.segment_seconds == 1) {
		s.segment_seconds = 2;
		add_note(r_notes, "segment_seconds clamped to 2");
	}
	read_int(p_settings, "max_disk_mb", 50, 5000, s.max_disk_mb, r_notes);
	read_int(p_settings, "min_game_fps", 0, 240, s.min_game_fps, r_notes);

	if (p_settings.has("output_dir")) {
		const Variant value = p_settings["output_dir"];
		if (value.get_type() == Variant::STRING && !String(value).strip_edges().is_empty()) {
			s.output_dir = String(value).strip_edges();
		} else {
			add_note(r_notes, "output_dir ignored (not a non-empty string)");
		}
	}
	if (p_settings.has("required_feature")) {
		const Variant value = p_settings["required_feature"];
		if (value.get_type() == Variant::STRING || value.get_type() == Variant::STRING_NAME) {
			s.required_feature = String(value).strip_edges();
		} else {
			add_note(r_notes, "required_feature ignored (not a string)");
		}
	}
	if (p_settings.has("allow_in_editor")) {
		const Variant value = p_settings["allow_in_editor"];
		if (value.get_type() == Variant::BOOL) {
			s.allow_in_editor = bool(value);
		} else {
			add_note(r_notes, "allow_in_editor ignored (not a bool)");
		}
	}

	const Dictionary defaults = RecorderSettings().to_dictionary();
	const Array keys = p_settings.keys();
	for (int64_t i = 0; i < keys.size(); i++) {
		if (!defaults.has(keys[i])) {
			add_note(r_notes, "unknown setting '" + String(keys[i]) + "' ignored");
		}
	}
	return s;
}

Dictionary RecorderSettings::to_dictionary() const {
	Dictionary d;
	d["height"] = height;
	d["fps"] = fps;
	d["max_bitrate_kbps"] = max_bitrate_kbps;
	d["buffer_seconds"] = buffer_seconds;
	d["segment_seconds"] = segment_seconds;
	d["output_dir"] = output_dir;
	d["max_disk_mb"] = max_disk_mb;
	d["min_game_fps"] = min_game_fps;
	d["required_feature"] = required_feature;
	d["allow_in_editor"] = allow_in_editor;
	return d;
}

} // namespace playtrail
