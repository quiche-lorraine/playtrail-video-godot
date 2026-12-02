#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/string.hpp>

#include "backend.h"

namespace playtrail {

// Writes clips on its own thread: the main thread only queues a request and
// gets the future path back. A clip is written to "<path>.tmp", then renamed:
// a visible clip file is always complete.
class ClipWriter {
public:
	using SavedCallback = std::function<void(const godot::String &, const godot::Dictionary &)>;
	using FailedCallback = std::function<void(const godot::String &, const godot::String &)>;

	struct Job {
		std::shared_ptr<Backend> backend;
		godot::String directory; // absolute
		godot::String path; // absolute, final name
		godot::String reason;
		double seconds = 0.0;
		int64_t max_disk_bytes = 0;
	};

	ClipWriter() = default;
	~ClipWriter();

	void set_callbacks(SavedCallback p_saved, FailedCallback p_failed);
	// Main thread. Never blocks (the queue lock is only held to push).
	void enqueue(Job p_job);
	// Main thread. Pending clips fail with p_reason, the clip being written is
	// abandoned at its next chunk. Never waits for the writer.
	void abort_all(const godot::String &p_reason);
	// Extension shutdown: abandons everything and joins the thread, which
	// returns within one chunk write.
	void shutdown();

private:
	void _loop();
	void _process(const Job &p_job);
	void _prepare_directory(const godot::String &p_directory);
	int64_t _directory_usage(const godot::String &p_directory) const;

	std::mutex mutex;
	std::condition_variable wake;
	std::deque<Job> jobs;
	std::thread thread;
	bool quit = false;
	std::atomic<bool> abort_current{ false };
	godot::String prepared_directory;
	SavedCallback on_saved;
	FailedCallback on_failed;
};

} // namespace playtrail
