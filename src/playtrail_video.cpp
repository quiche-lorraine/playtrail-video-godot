#include "playtrail_video.h"

#include <godot_cpp/core/class_db.hpp>

namespace godot {

PlaytrailVideo::Status PlaytrailVideo::get_status() const {
	return STATUS_UNAVAILABLE;
}

void PlaytrailVideo::_bind_methods() {
	ClassDB::bind_method(D_METHOD("get_status"), &PlaytrailVideo::get_status);
	BIND_ENUM_CONSTANT(STATUS_UNAVAILABLE);
}

} // namespace godot
