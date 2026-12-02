#pragma once

#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/string.hpp>

namespace playtrail {

// Settings of start(), with the defaults and bounds of docs/api.md.
struct RecorderSettings {
	int height = 720;
	int fps = 30;
	int max_bitrate_kbps = 3000;
	int buffer_seconds = 30;
	int segment_seconds = 0;
	godot::String output_dir = "user://playtrail_video";
	int max_disk_mb = 500;
	int min_game_fps = 0;
	godot::String required_feature = "playtest";
	bool allow_in_editor = false;

	// Reads the keys of p_settings over the defaults. Values out of bounds are
	// clamped; unknown keys and wrong types are ignored. r_notes lists what was
	// changed or ignored (empty when everything was taken as is).
	static RecorderSettings from_dictionary(const godot::Dictionary &p_settings, godot::String &r_notes);
	godot::Dictionary to_dictionary() const;
};

} // namespace playtrail
