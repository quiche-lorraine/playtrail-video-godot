#!/usr/bin/env python
# Build script for the Playtrail Video GDExtension.
# Usage: scons platform=<linux|windows> target=<template_debug|template_release>
# The library is built against the Godot 4.6 API (oldest supported minor),
# and loads in 4.6 and later.

env = SConscript("godot-cpp/SConstruct", {"api_version": "4.6"})

env.Append(CPPPATH=["src/", "thirdparty/vulkan-headers/include/", "thirdparty/libva/", "thirdparty/libva-generated/"])
if env["platform"] == "linux":
    env.Append(LIBS=["dl"])
if env["platform"] == "windows":
    env.Append(LIBS=["ole32"]) # COM, for Media Foundation (mfplat.dll itself is loaded at run time)
sources = Glob("src/*.cpp")
if env["target"] == "template_release":
    # Test backends and the test encoder never ship in a release build.
    test_only = ["fake_backend.cpp", "pcm_test_encoder.cpp", "capture_backend.cpp"]
    sources = [s for s in sources if s.name not in test_only]

library = env.SharedLibrary(
    "addons/playtrail_video/bin/libplaytrail_video{}{}".format(env["suffix"], env["SHLIBSUFFIX"]),
    source=sources,
)

Default(library)
