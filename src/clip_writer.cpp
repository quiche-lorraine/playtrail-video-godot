#include "clip_writer.h"

#include "thread_util.h"

#include <godot_cpp/classes/dir_access.hpp>
#include <godot_cpp/classes/file_access.hpp>
#include <godot_cpp/variant/packed_string_array.hpp>

using namespace godot;

namespace playtrail {

ClipWriter::~ClipWriter() {
	shutdown();
}

void ClipWriter::set_callbacks(SavedCallback p_saved, FailedCallback p_failed) {
	std::lock_guard<std::mutex> lock(shared->mutex);
	shared->on_saved = std::move(p_saved);
	shared->on_failed = std::move(p_failed);
}

void ClipWriter::enqueue(Job p_job) {
	{
		std::lock_guard<std::mutex> lock(shared->mutex);
		if (!thread.joinable()) {
			shared->quit = false;
			shared->done = false;
			thread = std::thread(&ClipWriter::_loop, shared);
		}
		shared->jobs.push_back(std::move(p_job));
	}
	shared->wake.notify_one();
}

void ClipWriter::abort_all(const String &p_reason) {
	std::deque<Job> dropped;
	FailedCallback on_failed;
	{
		std::lock_guard<std::mutex> lock(shared->mutex);
		dropped.swap(shared->jobs);
		shared->abort_current = true;
		on_failed = shared->on_failed;
	}
	for (const Job &job : dropped) {
		if (on_failed) {
			on_failed(job.path, p_reason);
		}
	}
}

bool ClipWriter::shutdown(int p_timeout_msec) {
	{
		std::lock_guard<std::mutex> lock(shared->mutex);
		shared->quit = true;
		shared->jobs.clear();
		shared->abort_current = true;
		shared->on_saved = nullptr;
		shared->on_failed = nullptr;
	}
	shared->wake.notify_one();
	return join_with_timeout(thread, shared->done, p_timeout_msec);
}

void ClipWriter::_loop(std::shared_ptr<Shared> p_shared) {
	while (true) {
		Job job;
		{
			std::unique_lock<std::mutex> lock(p_shared->mutex);
			p_shared->wake.wait(lock, [&] { return p_shared->quit || !p_shared->jobs.empty(); });
			if (p_shared->quit) {
				break;
			}
			job = std::move(p_shared->jobs.front());
			p_shared->jobs.pop_front();
			p_shared->abort_current = false;
		}
		_process(*p_shared, job);
	}
	p_shared->done = true;
}

void ClipWriter::_prepare_directory(Shared &p_shared, const String &p_directory) {
	if (p_shared.prepared_directory == p_directory) {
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
	p_shared.prepared_directory = p_directory;
}

int64_t ClipWriter::_directory_usage(const String &p_directory) {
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

void ClipWriter::_process(Shared &p_shared, const Job &p_job) {
	SavedCallback on_saved;
	FailedCallback on_failed;
	{
		std::lock_guard<std::mutex> lock(p_shared.mutex);
		on_saved = p_shared.on_saved;
		on_failed = p_shared.on_failed;
	}
	auto fail = [&](const String &p_reason) {
		if (on_failed) {
			on_failed(p_job.path, p_reason);
		}
	};

	_prepare_directory(p_shared, p_job.directory);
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
	const bool ok = p_job.backend &&
			(p_job.segment ? p_job.backend->write_segment(file, meta, reason, p_shared.abort_current)
						   : p_job.backend->write_clip(p_job.seconds, file, meta, reason, p_shared.abort_current));
	const int64_t bytes = ok ? int64_t(file->get_position()) : 0;
	file->close();
	file.unref();
	if (!ok || p_shared.abort_current.load()) {
		DirAccess::remove_absolute(temporary);
		if (p_job.segment && reason.is_empty() && !p_shared.abort_current.load()) {
			return; // no new segment yet: nothing to report
		}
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
