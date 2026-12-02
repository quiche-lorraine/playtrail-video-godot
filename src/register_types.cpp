#include "register_types.h"

#include <gdextension_interface.h>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/core/defs.hpp>
#include <godot_cpp/godot.hpp>

#include "playtrail_video.h"
#include "thread_util.h"

using namespace godot;

namespace {
PlaytrailVideo *singleton = nullptr;
} // namespace

void initialize_playtrail_video_module(ModuleInitializationLevel p_level) {
	if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) {
		return;
	}
	playtrail::pin_library();
	GDREGISTER_CLASS(PlaytrailVideo);
	singleton = memnew(PlaytrailVideo);
	Engine::get_singleton()->register_singleton(PlaytrailVideo::SINGLETON_NAME, singleton);
}

void uninitialize_playtrail_video_module(ModuleInitializationLevel p_level) {
	if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) {
		return;
	}
	if (singleton != nullptr) {
		singleton->shutdown();
		Engine::get_singleton()->unregister_singleton(PlaytrailVideo::SINGLETON_NAME);
		memdelete(singleton);
		singleton = nullptr;
	}
}

extern "C" {
GDExtensionBool GDE_EXPORT playtrail_video_library_init(GDExtensionInterfaceGetProcAddress p_get_proc_address,
		const GDExtensionClassLibraryPtr p_library, GDExtensionInitialization *r_initialization) {
	GDExtensionBinding::InitObject init_obj(p_get_proc_address, p_library, r_initialization);
	init_obj.register_initializer(initialize_playtrail_video_module);
	init_obj.register_terminator(uninitialize_playtrail_video_module);
	init_obj.set_minimum_library_initialization_level(MODULE_INITIALIZATION_LEVEL_SCENE);
	return init_obj.init();
}
}
