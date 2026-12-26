cmake_minimum_required(VERSION 3.24)

project(SoundSplice
  VERSION 0.9.0
  DESCRIPTION "SoundSplice — a focused audio editor"
  HOMEPAGE_URL "https://github.com/skynab/SoundSplice"
  LANGUAGES C CXX)

# ---- Global settings ---------------------------------------------------------
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Default to a Release build for single-config generators.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
  set_property(CACHE CMAKE_BUILD_TYPE PROPERTY STRINGS Debug Release RelWithDebInfo MinSizeRel)
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# JUCE refuses to compile under Xcode 15.0's Clang, citing a linker bug that
# can produce broken binaries — accepted here for local dev/test builds via
# JUCE's own escape hatch. A release build meant to ship should still be made
# on (or verified against) Xcode 15.1 or later.
add_compile_definitions(JUCE_SILENCE_XCODE_15_LINKER_WARNING=1)

# The DSP code uses M_PI, which MSVC's <cmath> only defines on request.
if(MSVC)
  add_compile_definitions(_USE_MATH_DEFINES)
endif()

# MP3 import on Linux. macOS and Windows read MP3 through the system's
# decoders (Core Audio, Windows Media), which registerBasicFormats includes;
# Linux has none, so without JUCE's own decoder - off by default - an .mp3
# offered for import there simply wouldn't open.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_compile_definitions(JUCE_USE_MP3AUDIOFORMAT=1)
endif()

option(SOUNDSPLICE_BUILD_APP   "Build the SoundSplice application (pulls JUCE)" ON)
option(SOUNDSPLICE_BUILD_TESTS "Build unit tests (pulls Catch2)"                 ON)
option(SOUNDSPLICE_BUILD_TOOLS "Build command-line tools (needs JUCE)"          ON)
# JUCE's link-time optimisation, for Release builds of the app. It moves the
# app's code generation into the link, which then takes minutes after even a
# one-file change; CI turns it off for everything but release tags.
option(SOUNDSPLICE_LTO "Link-time optimisation for the app's Release build" ON)

# Debug symbols for the programs an MSVC Release build ships: a .pdb beside
# each, so the minidump a crash leaves (src/app/CrashReports.cpp) can be read
# against the build that made it. CI keeps them for release tags only, as
# debug information makes every object file several times larger.
option(SOUNDSPLICE_RELEASE_SYMBOLS "Write a .pdb beside the app and the CLI in an MSVC Release build" ON)

#   soundsplice_release_symbols(<target> [ALWAYS])
#
# ALWAYS gives the target its .pdb even with SOUNDSPLICE_RELEASE_SYMBOLS off,
# for a small test program whose own symbols a test reads.
#
# The code in the program is the same. /Z7 keeps each file's debug information
# in its object file, which ccache can cache (it can't with /Zi's shared .pdb),
# and the linker gathers it into the program's .pdb; the libraries it links
# have none of their own, so their functions are named there but have no source
# lines. /DEBUG on its own would turn off /OPT:REF and /OPT:ICF and turn on
# incremental linking, so those are set back. /PDBALTPATH has the program name
# its .pdb by file name alone, not by the path of the machine that built it.
# The name is given, not the linker's %_PDB%: the Visual Studio generator
# doubles each %, and the program then named "%%%<name>.pdb%%%", found nowhere.
function(soundsplice_release_symbols target)
  cmake_parse_arguments(PARSE_ARGV 1 arg "ALWAYS" "" "")
  if(MSVC AND (SOUNDSPLICE_RELEASE_SYMBOLS OR arg_ALWAYS))
    target_compile_options(${target} PRIVATE $<$<CONFIG:Release>:/Z7>)
    target_link_options(${target} PRIVATE
      "$<$<CONFIG:Release>:/DEBUG:FULL;/OPT:REF;/OPT:ICF;/INCREMENTAL:NO;/PDBALTPATH:$<TARGET_PDB_FILE_NAME:${target}>>")
  endif()
endfunction()

enable_testing()

include(cmake/get_cpm.cmake)
include(cmake/pch.cmake)

# ---- Framework-independent layers -------------------------------------------
# The real-time primitives are pure C++ with no JUCE dependency, so they build
# and test fast and in isolation. Everything on the audio thread trusts them.
add_subdirectory(src/rt)

# The model's few compiled tables - see src/model/CMakeLists.txt.
add_subdirectory(src/model)

# Time-stretching and pitch-shifting (MIT, header-only) - see cmake/stretch.cmake.
include(cmake/stretch.cmake)

# ---- Application (JUCE) ------------------------------------------------------
if(SOUNDSPLICE_BUILD_APP)
  CPMAddPackage(
    NAME JUCE
    GITHUB_REPOSITORY juce-framework/JUCE
    GIT_TAG 8.0.14
    VERSION 8.0.14)

  # The MP3 encoder. JUCE can write every other export format but not this one
  # — see cmake/lame.cmake. Included here rather than in src/app because the
  # bounce tool and the GUI tests link the same export code.
  include(cmake/lame.cmake)

  # Opus and WavPack decoders, for import - see cmake/codecs.cmake.
  include(cmake/codecs.cmake)

  # VisualOn's AAC encoder, for M4A export on Linux - see cmake/voaacenc.cmake.
  include(cmake/voaacenc.cmake)

  # CLAP's headers, for hosting CLAP plugins - see cmake/clap.cmake.
  include(cmake/clap.cmake)

  # Lua, for scripting - see cmake/lua.cmake.
  include(cmake/lua.cmake)

  # RNNoise, for AI speech enhancement - see cmake/rnnoise.cmake.
  include(cmake/rnnoise.cmake)

  # whisper.cpp, for transcription - see cmake/whisper.cmake.
  include(cmake/whisper.cmake)

  # ONNX Runtime, for stem separation - see cmake/onnxruntime.cmake.
  include(cmake/onnxruntime.cmake)

  # The third-party notices, from all of the above - see cmake/notices.cmake.
  include(cmake/notices.cmake)

  add_subdirectory(src/app)

  # Tools link JUCE, so they build only when the app (and thus JUCE) is enabled.
  if(SOUNDSPLICE_BUILD_TOOLS)
    add_subdirectory(tools/bounce)
    add_subdirectory(tools/cli)
  endif()

  # The Windows installer - see cmake/Packaging.cmake.
  include(cmake/Packaging.cmake)
endif()

# ---- Tests -------------------------------------------------------------------
if(SOUNDSPLICE_BUILD_TESTS)
  CPMAddPackage(
    NAME Catch2
    GITHUB_REPOSITORY catchorg/Catch2
    GIT_TAG v3.5.2
    VERSION 3.5.2)
  add_subdirectory(tests)
endif()

# ---- Configure summary -------------------------------------------------------
message(STATUS "")
message(STATUS "SoundSplice ${PROJECT_VERSION}")
message(STATUS "  Build type : ${CMAKE_BUILD_TYPE}")
message(STATUS "  Build app  : ${SOUNDSPLICE_BUILD_APP}")
message(STATUS "  Build tests: ${SOUNDSPLICE_BUILD_TESTS}")
message(STATUS "")
