# The SoundSplice application target. Phase 0 is a minimal JUCE GUI app that
# opens a window and plays a test tone through the audio device — proof that the
# whole path (device manager → audio callback → output) works on every platform.

# MICROPHONE_PERMISSION_ENABLED is what puts NSMicrophoneUsageDescription into
# the bundle's Info.plist, and on macOS 10.14+ that key is the whole of whether
# an app can record. Without it the OS never shows the permission prompt and
# never grants access - but CoreAudio still opens the input device and still
# delivers buffers, full of zeros. So recording appeared to work: the transport
# rolled, a take was written, a track appeared, and it was silent. JUCE does not
# request the permission itself on macOS (RuntimePermissions::request is an
# Android-only implementation and returns true everywhere else), so there is no
# runtime fallback for a missing key.
juce_add_gui_app(SoundSplice
  PRODUCT_NAME "SoundSplice"
  COMPANY_NAME "Anthony Lazzaro"
  BUNDLE_ID    "com.anthonylazzaro.soundsplice"
  VERSION      "${PROJECT_VERSION}"
  # The application mark: the .exe's icon on Windows, so the shortcuts the
  # installer makes (cmake/Packaging.cmake) show it too, and the .app's.
  ICON_BIG     "${PROJECT_SOURCE_DIR}/resources/branding/SoundSplice-logo-512.png"
  MICROPHONE_PERMISSION_ENABLED TRUE
  MICROPHONE_PERMISSION_TEXT    "SoundSplice needs the microphone to record audio tracks.")

# MainComponent is one class split across several files by area, rather than one
# file of several thousand lines. MainComponentInternal.h holds what they share.
# Everything but the entry point, as one list: the app tests
# (tests/app_integration) build the same MainComponent the app does.
set(SOUNDSPLICE_APP_SOURCES
  ${CMAKE_CURRENT_SOURCE_DIR}/CrashReports.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/DarkTitleBar.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Analyze.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_AudioEdit.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_AutomationWrite.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Commands.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Effects.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Finishing.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Generate.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Keyboard.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_ImportExport.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Layout.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Shell.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Stems.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Loudness.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Markers.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Project.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Recording.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Repair.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_TimeSelection.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Tracks.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_Transport.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/MainComponent_WaveformFiles.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/ThirdPartyNotices.cpp
  ${PROJECT_SOURCE_DIR}/src/engine/AudioEngine.cpp
  ${PROJECT_SOURCE_DIR}/src/engine/KemarHrtf.cpp
  ${PROJECT_SOURCE_DIR}/src/engine/ClapFormat.cpp
  ${PROJECT_SOURCE_DIR}/src/engine/AudioFormats.cpp
  ${PROJECT_SOURCE_DIR}/src/engine/Mp3Encoder.cpp
  ${PROJECT_SOURCE_DIR}/src/engine/Transcriber.cpp
  ${PROJECT_SOURCE_DIR}/src/engine/StemSeparator.cpp
  CACHE INTERNAL "MainComponent and what it needs, without Main.cpp")

target_sources(SoundSplice PRIVATE
  Main.cpp
  ${SOUNDSPLICE_APP_SOURCES})

# Microphone permission is a per-platform question with only one real answer
# today (see app/MicrophonePermission.h): macOS gates it and can prompt for it,
# nowhere else does. The macOS implementation needs AVFoundation, and so has to
# be Objective-C++ — hence a separate translation unit rather than an #ifdef
# inside MainComponent.cpp.
if (APPLE)
  target_sources(SoundSplice PRIVATE MicrophonePermission_mac.mm)
  target_link_libraries(SoundSplice PRIVATE
    "-framework AVFoundation"
    "-framework AppKit")
else()
  target_sources(SoundSplice PRIVATE MicrophonePermission_generic.cpp)
endif()

# Trim JUCE features we don't need yet — this also removes system dependencies
# (WebKit, libcurl) that would otherwise be required to build on Linux.
target_compile_definitions(SoundSplice PRIVATE
  JUCE_PLUGINHOST_VST3=1
  JUCE_PLUGINHOST_AU=1
  JUCE_PLUGINHOST_LV2=1
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
  JUCE_USE_CAMERA=0
  JUCE_APPLICATION_NAME_STRING="$<TARGET_PROPERTY:SoundSplice,JUCE_PRODUCT_NAME>"
  JUCE_APPLICATION_VERSION_STRING="$<TARGET_PROPERTY:SoundSplice,JUCE_VERSION>"
  SOUNDSPLICE_HOMEPAGE_URL="${PROJECT_HOMEPAGE_URL}")

# -Wfloat-equal (part of juce_recommended_warning_flags below) flags every
# `==`/`!=` on a float, but this codebase uses exact float equality
# deliberately and throughout: settings structs compare bit-for-bit so
# undo/history can tell "unchanged" from "changed" (see DragCommit.h's
# commitStructDrag), and a few DSP hot paths skip a ramp when a start value
# exactly equals its end value (see MixerTrack.h). None of that is the
# fuzzy-comparison bug the warning exists to catch, so it's just noise here.
# A target's own compile options are always placed *before* flags inherited
# from linked interface libraries, so "-Wno-float-equal" can't just be added
# as a normal compile option — it would be overridden by
# juce_recommended_warning_flags' "-Wfloat-equal" later on the same command
# line. Linking one more tiny interface library, after that one, works
# because linked libraries' flags are concatenated in link order.
# MSVC has no float-equal warning (and cl rejects the flag outright), so the
# suppression only applies to GCC/Clang.
add_library(soundsplice_no_float_equal_warning INTERFACE)
target_compile_options(soundsplice_no_float_equal_warning INTERFACE
  $<$<NOT:$<CXX_COMPILER_ID:MSVC>>:-Wno-float-equal>)

target_link_libraries(SoundSplice
  PRIVATE
    soundsplice::rt
    soundsplice::model
    lame::mp3
    opusfile::opusfile
    WavPack::WavPack
    lua::lua
    rnnoise::rnnoise
    whisper
    soundsplice_onnxruntime
    juce::juce_audio_utils
    juce::juce_video
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
    soundsplice_no_float_equal_warning)

if(SOUNDSPLICE_LTO)
  target_link_libraries(SoundSplice PUBLIC juce::juce_recommended_lto_flags)
endif()
soundsplice_release_symbols(SoundSplice) # a .pdb, for crash reports' minidumps

# ONNX Runtime beside the app, for stem separation - see cmake/onnxruntime.cmake.
soundsplice_bundle_onnxruntime(SoundSplice NOTICES)
soundsplice_use_aac_encoder(SoundSplice NOTICES)
target_link_libraries(SoundSplice PRIVATE clap::headers) # CLAP hosting: engine/ClapFormat.h
# The third-party notices, for Help > Third-Party Licences - see cmake/notices.cmake.
target_link_libraries(SoundSplice PRIVATE soundsplice_notices)

# See cmake/pch.cmake.
soundsplice_precompile(SoundSplice
  <juce_audio_utils/juce_audio_utils.h>
  <juce_video/juce_video.h>)
