# Unit tests. The real-time primitives have no JUCE dependency, so this target
# builds and runs fast â€” configure with -DSOUNDSPLICE_BUILD_APP=OFF for a quick
# test-only loop that doesn't pull JUCE.
add_executable(soundsplice_tests
  rt/SpscRingBufferTests.cpp
  engine/TempoMapTests.cpp
  engine/TransportTests.cpp
  engine/InterpolationTests.cpp
  engine/ClipFadeTests.cpp
  engine/ClipChannelsTests.cpp
  engine/ClipEnvelopeTests.cpp
  engine/SequencerMathTests.cpp
  engine/MetronomeMathTests.cpp
  engine/RawPcmTests.cpp
  engine/PcmContainersTests.cpp
  engine/ChannelLayoutTagsTests.cpp
  engine/AdmTests.cpp
  engine/Mp4TagsTests.cpp
  engine/VarispeedTests.cpp
  engine/ResampleTests.cpp
  engine/StemSplitTests.cpp
  engine/LoudnessTests.cpp
  engine/DcBlockerTests.cpp
  engine/ToneDspTests.cpp
  engine/GeneratorsTests.cpp
  engine/AmplitudeAnalysisTests.cpp
  engine/RepairTests.cpp
  engine/DynamicsDspTests.cpp
  engine/PaulstretchTests.cpp
  engine/SpectrogramTests.cpp
  engine/SpectralEditTests.cpp
  engine/ClipSpectralEditsTests.cpp
  engine/ParametricEqTests.cpp
  engine/DynamicsProcessorTests.cpp
  engine/ThirdOctaveEqTests.cpp
  engine/MatchEqTests.cpp
  engine/ConvolverTests.cpp
  engine/PluckAndRoomToneTests.cpp
  engine/OnsetDetectionTests.cpp
  engine/CenterChannelTests.cpp
  engine/VocoderTests.cpp
  engine/StereoScopeTests.cpp
  engine/AdaptiveNoiseReductionTests.cpp
  engine/HqStretchTests.cpp
  engine/PitchDetectionTests.cpp
  engine/DereverbTests.cpp
  engine/OscillatorTests.cpp
  engine/AutomationCurveTests.cpp
  engine/WaveshaperTests.cpp
  engine/PedalDspTests.cpp
  engine/MasteringDspTests.cpp
  engine/NoiseReductionTests.cpp
  engine/AudioEditsTests.cpp
  engine/SampleSequenceTests.cpp
  engine/SilenceDetectionTests.cpp
  engine/TimeStretchTests.cpp
  engine/SpectrumTests.cpp
  engine/CabinetIrTests.cpp
  engine/DelayLineTests.cpp
  engine/DitherTests.cpp
  engine/EqPedalTests.cpp
  engine/OversamplerTests.cpp
  engine/StateVariableFilterTests.cpp
  engine/ShelfPeakFilterTests.cpp
  engine/ReverbTests.cpp
  engine/MixRoutingTests.cpp
  engine/DiagnosticsTests.cpp
  engine/TempoDetectTests.cpp
  engine/WarpCurveTests.cpp
  engine/Mp4WriterTests.cpp
  model/HistoryTests.cpp
  model/SongTests.cpp
  model/SerializationTests.cpp
  model/TakesTests.cpp
  model/StemsTests.cpp
  model/RazorEditsTests.cpp
  model/TrackGroupsTests.cpp
  model/FoldersTests.cpp
  model/RoutingTests.cpp
  model/TempoChangesTests.cpp
  model/WarpTests.cpp
  model/FavoritesTests.cpp
  model/TemplatesTests.cpp
  engine/CdImageTests.cpp
  engine/DeliverySpecTests.cpp
  model/SongDiffTests.cpp
  model/TextEditTests.cpp
  model/TranscriptExportTests.cpp
  engine/ReferenceABTests.cpp
  model/EssentialSoundTests.cpp
  model/EffectParamsTests.cpp
  model/EffectPresetsTests.cpp
  model/TimebaseTests.cpp
  model/MarkersTests.cpp
  model/MarkerEditsTests.cpp
  model/TimeSelectionTests.cpp
  model/ArrangementEditsTests.cpp
  model/TrackChannelsTests.cpp
  model/TrackResampleTests.cpp
  model/ClipEnvelopeSaveTests.cpp
  model/MasteringPresetsTests.cpp
  model/AutomationLaneTests.cpp
  app/TimelineGeometryTests.cpp
  app/ClipPreviewTests.cpp
  app/DockLayoutTreeTests.cpp
  app/WorkspaceLayoutsTests.cpp
  app/AudioSelectionTests.cpp
  app/WaveformPeaksTests.cpp
  app/SampleDetailTests.cpp
  app/EnvelopeGeometryTests.cpp
  app/SampleDrawTests.cpp
  app/WaveformScaleTests.cpp
  app/RenderProgressTests.cpp
  app/TrackSelectionTests.cpp
  app/RecordingPlanTests.cpp
  app/AutomationGeometryTests.cpp
  app/AutomationLanesTests.cpp
  app/AutomationRecorderTests.cpp
  app/ExportPlanTests.cpp
  app/DragCommitTests.cpp
  app/ClipWindowTests.cpp
  app/ClipTimeMappingTests.cpp
  app/TimelineZoomTests.cpp
  app/AutosaveTests.cpp
  app/TimeFormatTests.cpp
  app/SnapTargetsTests.cpp
  app/OpenFilesTests.cpp
  app/TakeLanesTests.cpp
  app/LoudnessMatchTests.cpp
  app/AdmObjectsTests.cpp)

target_link_libraries(soundsplice_tests
  PRIVATE
    soundsplice::rt
    soundsplice::model
    Catch2::Catch2WithMain)

target_compile_features(soundsplice_tests PRIVATE cxx_std_20)

# See cmake/pch.cmake.
soundsplice_precompile(soundsplice_tests
  <catch2/catch_test_macros.hpp>
  <catch2/catch_approx.hpp>
  <catch2/matchers/catch_matchers_floating_point.hpp>)

# Register each Catch2 TEST_CASE with CTest.
list(APPEND CMAKE_MODULE_PATH "${Catch2_SOURCE_DIR}/extras")
include(Catch)
catch_discover_tests(soundsplice_tests)

# GUI smoke tests. Separate from soundsplice_tests because these link JUCE's GUI
# module and construct real Components â€” the headless suite deliberately does
# not, so nothing in it can see a Component at all. That gap is how a pedal
# shipped whose controls were laid out and shown while never being parented,
# passing every check. These cover the things that go wrong on the way to the
# screen: parenting, bounds, visibility and hit-testing.
if (SOUNDSPLICE_BUILD_APP)
  add_executable(soundsplice_gui_tests
    gui/ArrangementViewTests.cpp
    gui/AudioExportTests.cpp
  gui/AudioEditorPaneTests.cpp
    gui/DesignSnapshots.cpp
    gui/XErrorHandling.cpp
  gui/AudioFileTypesTests.cpp
    gui/IconsTests.cpp
    gui/AutomationPaneTests.cpp
    gui/RetroRecorderTests.cpp
    gui/ShortcutsTests.cpp
    gui/CommandTableTests.cpp
    gui/UpdateCheckTests.cpp
    gui/CrashReportsTests.cpp
    ${PROJECT_SOURCE_DIR}/src/app/CrashReports.cpp
    gui/WaveformCacheTests.cpp
    gui/RowWrapLayoutTests.cpp
    gui/StemNamingTests.cpp
    gui/ProjectMediaTests.cpp
    gui/SequenceAudioFormatTests.cpp
    gui/ClipStreamTests.cpp
    gui/ClipEnvelopePlaybackTests.cpp
    gui/PaneLayoutTests.cpp
    gui/PaneWiringTests.cpp
    gui/AudioFormatsTests.cpp
    gui/SpeakerLayoutTests.cpp
    gui/MultichannelMixTests.cpp
    gui/MasterLoudnessTests.cpp
    gui/SpectrogramImageTests.cpp
    gui/SpectrogramCacheTests.cpp
    gui/SpectralRenderTests.cpp
    gui/ParametricEqViewTests.cpp
    gui/TransferCurveViewTests.cpp
    gui/UtilityEffectsTests.cpp
    gui/PluginManagerTests.cpp
    gui/BusRoutingTests.cpp
    gui/BatchProcessTests.cpp
    gui/FileGridTests.cpp
    gui/CommandPaletteTests.cpp
    gui/ShortcutSetsTests.cpp
    gui/MacrosTests.cpp
    gui/ScriptingTests.cpp
    gui/OfflineRenderTests.cpp
    gui/TrackChannelsTests.cpp
    gui/PortableAacTests.cpp
    gui/ClapHostingTests.cpp
    gui/PreferencesDialogTests.cpp
    gui/ThemeTests.cpp
    gui/ScreensetsTests.cpp
    gui/ExportLoudnessTests.cpp
    gui/ExportTagsTests.cpp
    gui/RenderReportTests.cpp
    gui/RenderQueueTests.cpp
    gui/DeliveryPaneTests.cpp
    gui/HistoryPaneTests.cpp
    gui/SpeechEnhanceTests.cpp
    gui/TranscriberTests.cpp
    gui/StemSeparatorTests.cpp
    gui/TranscriptPaneTests.cpp
    gui/PreviewStripTests.cpp
    gui/FormDialogTests.cpp
    gui/RenderChecksTests.cpp
    gui/MediaFoundationTests.cpp
    gui/LicencesTests.cpp
    ${PROJECT_SOURCE_DIR}/src/app/ThirdPartyNotices.cpp
    ${PROJECT_SOURCE_DIR}/src/engine/AudioFormats.cpp
    ${PROJECT_SOURCE_DIR}/src/engine/AudioEngine.cpp
    ${PROJECT_SOURCE_DIR}/src/engine/KemarHrtf.cpp
    ${PROJECT_SOURCE_DIR}/src/engine/ClapFormat.cpp
    ${PROJECT_SOURCE_DIR}/src/engine/Mp3Encoder.cpp
    ${PROJECT_SOURCE_DIR}/src/engine/Transcriber.cpp
    ${PROJECT_SOURCE_DIR}/src/engine/StemSeparator.cpp)

  target_include_directories(soundsplice_gui_tests PRIVATE ${PROJECT_SOURCE_DIR}/src)

  target_compile_definitions(soundsplice_gui_tests PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_STANDALONE_APPLICATION=1
    # triggerClick() is asynchronous; pumping the queue needs the dispatch
    # loop, which JUCE gates behind this. Fine in a test binary.
    JUCE_MODAL_LOOPS_PERMITTED=1)

  # See src/app/CMakeLists.txt for why soundsplice_no_float_equal_warning exists:
  # this codebase's exact-float-equality checks (undo/history dedup, a couple
  # of DSP fast paths) aren't the fuzzy-comparison bug -Wfloat-equal exists
  # to catch, and this target links the same model/engine code that trips it.
  target_link_libraries(soundsplice_gui_tests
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
      Catch2::Catch2WithMain
      juce::juce_recommended_config_flags
      juce::juce_recommended_warning_flags
      soundsplice_no_float_equal_warning)

  target_compile_features(soundsplice_gui_tests PRIVATE cxx_std_20)

  soundsplice_precompile(soundsplice_gui_tests
    <juce_audio_utils/juce_audio_utils.h>
    <catch2/catch_test_macros.hpp>
    <catch2/catch_approx.hpp>
    <catch2/matchers/catch_matchers_floating_point.hpp>)
  soundsplice_bundle_onnxruntime(soundsplice_gui_tests)
  # Everywhere, so Windows checks what it writes with the system's decoder.
  soundsplice_use_aac_encoder(soundsplice_gui_tests ALWAYS)
  target_link_libraries(soundsplice_gui_tests PRIVATE clap::headers soundsplice_notices)

  # A CLAP of the tests' own to host (gui/ClapHostingTests.cpp): two plugins
  # in one file, built beside the tests and named to them.
  add_library(soundsplice_test_clap MODULE clap/TestPlugins.cpp)
  target_link_libraries(soundsplice_test_clap PRIVATE clap::headers)
  target_compile_features(soundsplice_test_clap PRIVATE cxx_std_20)
  set_target_properties(soundsplice_test_clap PROPERTIES PREFIX "" SUFFIX ".clap" OUTPUT_NAME "SoundSpliceTestPlugins")
  add_dependencies(soundsplice_gui_tests soundsplice_test_clap)
  target_compile_definitions(soundsplice_gui_tests PRIVATE SOUNDSPLICE_TEST_CLAP="$<TARGET_FILE:soundsplice_test_clap>")
  # A program that installs the crash reports and crashes, as it's told to
  # (gui/CrashReportsTests.cpp): a crash has to happen in a process of its own.
  add_executable(soundsplice_crash_probe crash/CrashProbe.cpp ${PROJECT_SOURCE_DIR}/src/app/CrashReports.cpp)
  target_include_directories(soundsplice_crash_probe PRIVATE ${PROJECT_SOURCE_DIR}/src)
  # Without JUCE_USE_CURL=0 juce_core includes curl/curl.h on Linux, which CI doesn't install.
  target_compile_definitions(soundsplice_crash_probe PRIVATE JUCE_STANDALONE_APPLICATION=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(soundsplice_crash_probe PRIVATE juce::juce_core juce::juce_recommended_config_flags)
  target_compile_features(soundsplice_crash_probe PRIVATE cxx_std_20)
  # The tests check a report names the probe's own functions, which on Windows
  # needs its .pdb, so a Release build gets one even when the app's are off (CI's).
  soundsplice_release_symbols(soundsplice_crash_probe ALWAYS)
  add_dependencies(soundsplice_gui_tests soundsplice_crash_probe)
  target_compile_definitions(soundsplice_gui_tests PRIVATE SOUNDSPLICE_CRASH_PROBE="$<TARGET_FILE:soundsplice_crash_probe>")
  catch_discover_tests(soundsplice_gui_tests)

  # The whole app, headless: a MainComponent built from the app's own sources
  # (SOUNDSPLICE_APP_SOURCES, set by src/app) and driven through its actions,
  # with its settings, autosave and audio folders in a temporary folder. For
  # what only shows in how the panes, the document and the engine work
  # together - which view plays what, what an edit touches, what Save writes.
  add_executable(soundsplice_app_tests
    app_integration/AppFixture.cpp
    app_integration/WaveformWorkflowTests.cpp
    app_integration/ProjectSaveTests.cpp
    app_integration/TranscriptExportTests.cpp
    app_integration/StemSeparationTests.cpp
    app_integration/MultichannelFileTests.cpp
    app_integration/MultichannelMixTests.cpp
    app_integration/WarpTempoTests.cpp
    app_integration/ClipArrangementTests.cpp
    app_integration/HelpMenuTests.cpp
    app_integration/CrashReportTests.cpp
    app_integration/MarketingShots.cpp
    ${SOUNDSPLICE_APP_SOURCES})
  if (APPLE)
    target_sources(soundsplice_app_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/app/MicrophonePermission_mac.mm)
    target_link_libraries(soundsplice_app_tests PRIVATE "-framework AVFoundation" "-framework AppKit")
  else()
    target_sources(soundsplice_app_tests PRIVATE ${PROJECT_SOURCE_DIR}/src/app/MicrophonePermission_generic.cpp)
  endif()

  target_include_directories(soundsplice_app_tests PRIVATE ${PROJECT_SOURCE_DIR}/src ${PROJECT_SOURCE_DIR}/src/app)

  # As the app's (src/app/CMakeLists.txt), so it is the same app.
  target_compile_definitions(soundsplice_app_tests PRIVATE
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_PLUGINHOST_LV2=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_USE_CAMERA=0
    JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1
    JUCE_APPLICATION_NAME_STRING="SoundSplice"
    JUCE_APPLICATION_VERSION_STRING="${PROJECT_VERSION}"
    SOUNDSPLICE_HOMEPAGE_URL="${PROJECT_HOMEPAGE_URL}")

  target_link_libraries(soundsplice_app_tests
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
      Catch2::Catch2WithMain
      juce::juce_recommended_config_flags
      juce::juce_recommended_warning_flags
      soundsplice_no_float_equal_warning)

  target_compile_features(soundsplice_app_tests PRIVATE cxx_std_20)

  soundsplice_precompile(soundsplice_app_tests
    <juce_audio_utils/juce_audio_utils.h>
    <juce_video/juce_video.h>
    <catch2/catch_test_macros.hpp>)
  soundsplice_bundle_onnxruntime(soundsplice_app_tests)
  soundsplice_use_aac_encoder(soundsplice_app_tests)
  target_link_libraries(soundsplice_app_tests PRIVATE clap::headers soundsplice_notices)
  catch_discover_tests(soundsplice_app_tests)
endif()
