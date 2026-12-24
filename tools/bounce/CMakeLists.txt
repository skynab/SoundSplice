# Headless offline-render smoke tool: renders a generated tone through a track
# to a WAV with no audio device, so the audio path can be verified in CI / by hand.
juce_add_console_app(soundsplice_bounce PRODUCT_NAME "soundsplice-bounce")

target_sources(soundsplice_bounce PRIVATE
  main.cpp
  ${PROJECT_SOURCE_DIR}/src/engine/AudioFormats.cpp
  ${PROJECT_SOURCE_DIR}/src/engine/ClapFormat.cpp
  ${PROJECT_SOURCE_DIR}/src/engine/Mp3Encoder.cpp)

# Plugin hosting is enabled here too so the smoke tool can verify it against a
# real plugin rather than a mock — see pluginHostingWorks in main.cpp. It
# links the *headless* hosting module: the GUI one carries plugin-editor
# support, which on macOS needs CoreAudioKit, and a console tool has no use for
# a window.
target_compile_definitions(soundsplice_bounce PRIVATE
  JUCE_PLUGINHOST_VST3=1
  JUCE_PLUGINHOST_AU=1
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0)

# See src/app/CMakeLists.txt for why soundsplice_no_float_equal_warning exists:
# this codebase's exact-float-equality checks (undo/history dedup, a couple
# of DSP fast paths) aren't the fuzzy-comparison bug -Wfloat-equal exists to
# catch, and this tool links the same engine code that trips it.
target_link_libraries(soundsplice_bounce
  PRIVATE
    soundsplice::rt
    soundsplice::model
    lame::mp3
    opusfile::opusfile
    WavPack::WavPack
    juce::juce_audio_formats
    juce::juce_audio_processors_headless
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
    soundsplice_no_float_equal_warning)

# See cmake/pch.cmake.
soundsplice_precompile(soundsplice_bounce
  <juce_audio_formats/juce_audio_formats.h>
  <juce_audio_processors_headless/juce_audio_processors_headless.h>)

# Register as a smoke test: it renders audio and exits non-zero if the output is
# silent, so CI verifies the track render path on every platform.
if(SOUNDSPLICE_BUILD_TESTS)
  add_test(NAME bounce_smoke COMMAND soundsplice_bounce)
endif()

# VisualOn's AAC encoder where M4A has no other (cmake/voaacenc.cmake).
soundsplice_use_aac_encoder(soundsplice_bounce)
target_link_libraries(soundsplice_bounce PRIVATE clap::headers) # CLAP hosting
