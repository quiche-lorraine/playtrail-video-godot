#include "clip_writer.h"

#include <godot_cpp/classes/dir_access.hpp>
#include <godot_cpp/classes/file_access.hpp>
#include <godot_cpp/variant/packed_string_array.hpp>

using namespace godot;

namespace playtrail {

ClipWriter::~ClipWriter() {
	shutdown();
}

void ClipWriter::set_callbacks(SavedCallback p_saved, FailedCallback p_failed) {
	on_saved = std::move(p_saved);
	on_failed = std::move(p_failed);
}

void ClipWriter::enqueue(Job p_job) {
	{
		std::lock_guard<std::mutex> lock(mutex);
		if (!thread.joinable()) {
			quit = false;
			thread = std::thread(&ClipWriter::_loop, this);
		}
		jobs.push_back(std::move(p_job));
	}
	wake.notify_one();
}

void ClipWriter::abort_all(const String &p_reason) {
	std::deque<Job> dropped;
	{
		std::lock_guard<std::mutex> lock(mutex);
		dropped.swap(jobs);
		abort_current = true;
	}
	for (const Job &job : dropped) {
		if (on_failed) {
			on_failed(job.path, p_reason);
		}
	}
}

void ClipWriter::shutdown() {
	{
		std::lock_guard<std::mutex> lock(mutex);
		quit = true;
		jobs.clear();
		abort_current = true;
	}
	wake.notify_one();
	if (thread.joinable()) {
		thread.join();
	}
}

void ClipWriter::_loop() {
	while (true) {
		Job job;
		{
			std::unique_lock<std::mutex> lock(mutex);
			wake.wait(lock, [this] { return quit || !jobs.empty(); });
			if (quit) {
				return;
			}
			job = std::move(jobs.front());
			jobs.pop_front();
			abort_current = false;
		}
		_process(job);
	}
}

void ClipWriter::_prepare_directory(const String &p_directory) {
	if (prepared_directory == p_directory) {
		return;
	}
	DirAccess::make_dir_recursive_absolute(p_directory);
	// Clips abandoned by a previous session (crash, forced quit).
	const PackedStringArray files = DirAccess::get_files_at(p_directory);
	for (int64_t i = 0; i < files.size(); i++) {
		if (files[i].ends_with(".tmp")) {
			DirAccess::remove_absolute(p_directory.path_join(files[i]));
		}
	}
	prepared_directory = p_directory;
}

int64_t ClipWriter::_directory_usage(const String &p_directory) const {
	int64_t total = 0;
	const PackedStringArray files = DirAccess::get_files_at(p_directory);
	for (int64_t i = 0; i < files.size(); i++) {
		Ref<FileAccess> file = FileAccess::open(p_directory.path_join(files[i]), FileAccess::READ);
		if (file.is_valid()) {
			total += int64_t(file->get_length());
		}
	}
	return total;
}

void ClipWriter::_process(const Job &p_job) {
	auto fail = [&](const String &p_reason) {
		if (on_failed) {
			on_failed(p_job.path, p_reason);
		}
	};

	_prepare_directory(p_job.directory);
	if (!DirAccess::dir_exists_absolute(p_job.directory)) {
		fail("cannot create the output directory");
		return;
	}
	// The SDK deletes the clips it has sent, so the usage is measured each time.
	if (_directory_usage(p_job.directory) >= p_job.max_disk_bytes) {
		fail("disk quota reached");
		return;
	}

	const String temporary = p_job.path + String(".tmp");
	Ref<FileAccess> file = FileAccess::open(temporary, FileAccess::WRITE);
	if (file.is_null()) {
		fail("cannot write the clip file");
		return;
	}
	ClipMetadata meta;
	String reason;
	const bool ok = p_job.backend && p_job.backend->write_clip(p_job.seconds, file, meta, reason, abort_current);
	const int64_t bytes = ok ? int64_t(file->get_position()) : 0;
	file->close();
	file.unref();
	if (!ok || abort_current.load()) {
		DirAccess::remove_absolute(temporary);
		fail(reason.is_empty() ? String("stopped") : reason);
		return;
	}
	if (DirAccess::rename_absolute(temporary, p_job.path) != OK) {
		DirAccess::remove_absolute(temporary);
		fail("cannot rename the clip file");
		return;
	}

	Dictionary info;
	info["reason"] = p_job.reason;
	info["duration"] = meta.duration;
	info["start_ticks_msec"] = meta.start_ticks_msec;
	info["end_ticks_msec"] = meta.end_ticks_msec;
	info["width"] = meta.width;
	info["height"] = meta.height;
	info["fps"] = meta.fps;
	info["bytes"] = bytes;
	info["dropped_frames"] = meta.dropped_frames;
	info["encoder"] = meta.encoder;
	if (on_saved) {
		on_saved(p_job.path, info);
	}
}

} // namespace playtrail
