#include "warn_once.h"

#include <atomic>

#include <godot_cpp/variant/utility_functions.hpp>

namespace playtrail {

namespace {
std::atomic<bool> warned{ false };
} // namespace

void warn_once(const godot::String &p_message) {
	bool expected = false;
	if (warned.compare_exchange_strong(expected, true)) {
		godot::UtilityFunctions::push_warning("PlaytrailVideo: " + p_message);
	}
}

bool has_warned() {
	return warned.load();
}

} // namespace playtrail
