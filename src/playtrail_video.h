#pragma once

#include <godot_cpp/classes/object.hpp>
#include <godot_cpp/core/binder_common.hpp>

namespace godot {

// Engine singleton exposed to GDScript as "PlaytrailVideo".
// V1 skeleton: the module is never available yet. The public API
// (start, stop, save_clip, signals) comes with ticket V3, once validated.
class PlaytrailVideo : public Object {
	GDCLASS(PlaytrailVideo, Object)

public:
	static constexpr const char *SINGLETON_NAME = "PlaytrailVideo";

	enum Status {
		STATUS_UNAVAILABLE = 0,
	};

	Status get_status() const;

protected:
	static void _bind_methods();
};

} // namespace godot

VARIANT_ENUM_CAST(PlaytrailVideo::Status);
