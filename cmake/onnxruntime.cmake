# ONNX Runtime 1.32.0 (MIT, Microsoft), for stem separation - see
# src/engine/StemSeparator.cpp.
#
# Microsoft's own prebuilt CPU library, pinned by its hash: building it from
# source would take longer than the rest of the app together. Not linked: the
# app opens it at run time, so it starts without it (and says why separation
# can't run), and the copy in Windows' System32 that Windows ML ships can't be
# picked up in its place. soundsplice_bundle_onnxruntime() puts it beside a
# target - in a Mac app's Frameworks - under a name with no version in it, the
# one the code looks for (SOUNDSPLICE_ONNXRUNTIME_LIBRARY).
#
# There's a build for Windows x64, Linux x64 and Apple Silicon - what CI
# builds. Anywhere else, or with -DSOUNDSPLICE_STEMS=OFF, the app is built
# without stem separation (SOUNDSPLICE_ONNXRUNTIME=0) and says so.
#
# No model is bundled: HTDemucs is 166 MB, and the licence of its weights is
# Meta's to settle (the Demucs README calls it unclear, MusDB being for
# research). The user picks a .onnx file in Preferences > Folders; Get Models
# opens the page one comes from.

option(SOUNDSPLICE_STEMS "Stem separation, with ONNX Runtime's prebuilt library" ON)

set(_ort_version 1.32.0)
set(_ort_archive "")
if(SOUNDSPLICE_STEMS)
  if(APPLE)
    set(_ort_arch "${CMAKE_OSX_ARCHITECTURES}")
    if(NOT _ort_arch)
      set(_ort_arch "${CMAKE_SYSTEM_PROCESSOR}")
    endif()
    if(_ort_arch STREQUAL "arm64")
      set(_ort_archive "onnxruntime-osx-arm64-${_ort_version}.tgz")
      set(_ort_hash    8ddca23f532b9d4fbb279ba9b08dab6c0ac94fdc9aec2eb44a1db7049216c043)
      set(_ort_glob    "lib/libonnxruntime.*.*.*.dylib")
      set(SOUNDSPLICE_ONNXRUNTIME_LIBRARY libonnxruntime.dylib)
    endif()
  elseif(WIN32)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_GENERATOR_PLATFORM MATCHES "ARM"
       AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "ARM|aarch64")
      set(_ort_archive "onnxruntime-win-x64-${_ort_version}.zip")
      set(_ort_hash    aaa1d04fcf86bd31e84b90bc0cbde80e632bd0720dcc5d8ba05c4fe45c09d127)
      set(_ort_glob    "lib/onnxruntime.dll")
      set(SOUNDSPLICE_ONNXRUNTIME_LIBRARY onnxruntime.dll)
    endif()
  elseif(CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    set(_ort_archive "onnxruntime-linux-x64-${_ort_version}.tgz")
    set(_ort_hash    bb169b7e374731730d2ae406fb39de7be4b315f413a9132efe896261c31bb503)
    set(_ort_glob    "lib/libonnxruntime.so.*.*.*")
    set(SOUNDSPLICE_ONNXRUNTIME_LIBRARY libonnxruntime.so)
  endif()
endif()

add_library(soundsplice_onnxruntime INTERFACE)
set(SOUNDSPLICE_ONNXRUNTIME_FILE "")

if(_ort_archive)
  CPMAddPackage(
    NAME           onnxruntime
    VERSION        ${_ort_version}
    URL            https://github.com/microsoft/onnxruntime/releases/download/v${_ort_version}/${_ort_archive}
    URL_HASH       SHA256=${_ort_hash}
    DOWNLOAD_ONLY  YES)

  # The library itself, not a link to it.
  file(GLOB _ort_found "${onnxruntime_SOURCE_DIR}/${_ort_glob}")
  list(FILTER _ort_found EXCLUDE REGEX "\\.(pdb|lib)$")
  list(GET _ort_found 0 SOUNDSPLICE_ONNXRUNTIME_FILE)
  if(NOT EXISTS "${SOUNDSPLICE_ONNXRUNTIME_FILE}")
    message(FATAL_ERROR "No ${_ort_glob} in ${onnxruntime_SOURCE_DIR}")
  endif()

  target_include_directories(soundsplice_onnxruntime SYSTEM INTERFACE "${onnxruntime_SOURCE_DIR}/include")
  target_compile_definitions(soundsplice_onnxruntime INTERFACE
    SOUNDSPLICE_ONNXRUNTIME=1
    "SOUNDSPLICE_ONNXRUNTIME_LIBRARY=\"${SOUNDSPLICE_ONNXRUNTIME_LIBRARY}\"")
  # Its licence and notices go with it (soundsplice_bundle_onnxruntime's NOTICES).
  set(SOUNDSPLICE_ONNXRUNTIME_NOTICES "")
  foreach(_notice LICENSE ThirdPartyNotices.txt)
    if(EXISTS "${onnxruntime_SOURCE_DIR}/${_notice}")
      list(APPEND SOUNDSPLICE_ONNXRUNTIME_NOTICES "${onnxruntime_SOURCE_DIR}/${_notice}")
    endif()
  endforeach()
else()
  target_compile_definitions(soundsplice_onnxruntime INTERFACE SOUNDSPLICE_ONNXRUNTIME=0)
  if(SOUNDSPLICE_STEMS)
    message(STATUS "No ONNX Runtime build for this platform: building without stem separation")
  endif()
endif()

# Puts the library where @p target's executable looks for it, after each
# build; with NOTICES, its licence and third-party notices too (beside it, or
# in a Mac app's Resources), as onnxruntime-*.txt, for the packages to carry.
function(soundsplice_bundle_onnxruntime target)
  if(NOT SOUNDSPLICE_ONNXRUNTIME_FILE)
    return()
  endif()
  cmake_parse_arguments(PARSE_ARGV 1 _bundle_arg "NOTICES" "" "")
  get_target_property(_bundle ${target} MACOSX_BUNDLE)
  if(APPLE AND _bundle)
    set(_destination "$<TARGET_BUNDLE_CONTENT_DIR:${target}>/Frameworks")
    set(_notices     "$<TARGET_BUNDLE_CONTENT_DIR:${target}>/Resources")
  else()
    set(_destination "$<TARGET_FILE_DIR:${target}>")
    set(_notices     "$<TARGET_FILE_DIR:${target}>")
  endif()
  set(_copy_notices "")
  if(_bundle_arg_NOTICES)
    foreach(_notice IN LISTS SOUNDSPLICE_ONNXRUNTIME_NOTICES)
      get_filename_component(_name "${_notice}" NAME_WE)
      list(APPEND _copy_notices
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_notice}" "${_notices}/onnxruntime-${_name}.txt")
    endforeach()
  endif()
  add_custom_command(TARGET ${target} POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${_destination}" "${_notices}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SOUNDSPLICE_ONNXRUNTIME_FILE}"
            "${_destination}/${SOUNDSPLICE_ONNXRUNTIME_LIBRARY}"
    ${_copy_notices}
    VERBATIM)
endfunction()
