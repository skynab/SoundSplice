# CLAP's headers, for hosting CLAP plugins (engine/ClapFormat.h): JUCE 8.0.14
# hosts VST3, AU and LV2 but not CLAP, so the host is the app's own, written
# against the standard's own C headers.
#
#   CLAP 1.2.11   MIT   https://github.com/free-audio/clap
#
# Header-only: nothing is compiled from it.

CPMAddPackage(
  NAME clap
  GITHUB_REPOSITORY free-audio/clap
  GIT_TAG 1.2.11
  DOWNLOAD_ONLY YES)

add_library(soundsplice_clap INTERFACE)
add_library(clap::headers ALIAS soundsplice_clap)
target_include_directories(soundsplice_clap SYSTEM INTERFACE "${clap_SOURCE_DIR}/include")
