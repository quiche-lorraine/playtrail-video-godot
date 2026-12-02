#pragma once

#include <atomic>
#include <chrono>
#include <thread>

namespace playtrail {

// Waits at most p_timeout_msec for a thread that signals p_done when it
// returns. Returns true if it was joined; false if it was detached because it
// is still busy (stuck in a driver call): the caller must then keep alive
// everything the thread uses. Never waits longer than the timeout (rule 2).
inline bool join_with_timeout(std::thread &r_thread, const std::atomic<bool> &p_done, int p_timeout_msec) {
	if (!r_thread.joinable()) {
		return true;
	}
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(p_timeout_msec);
	while (!p_done.load() && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	if (p_done.load()) {
		r_thread.join(); // it has returned: no wait
		return true;
	}
	r_thread.detach();
	return false;
}

// Keeps the extension's shared library loaded until the process ends, so that
// a detached thread never runs unloaded code.
void pin_library();

} // namespace playtrail
