#pragma once

#include <godot_cpp/variant/string.hpp>

namespace playtrail {

// Rule: the module reports a problem with a single push_warning per session.
// The first warning is printed, every later one is dropped (the reason stays
// available through get_status_reason()).
void warn_once(const godot::String &p_message);

// Tests only: whether a warning was already printed in this session.
bool has_warned();

} // namespace playtrail
