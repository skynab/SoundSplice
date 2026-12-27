# The third-party notices: everything the shipped programs carry that SoundSplice
# didn't write, each with its version, its licence, what it's for, and the
# licence's own text.
#
# Written when the build is configured, to notices/THIRD-PARTY-NOTICES.txt in
# the build folder, from the licence files of the very copies this build
# fetched, so a version bump brings its own wording with it. The app embeds the
# file and shows it in Help > Third-Party Licences (app/ThirdPartyNotices.h);
# the packages carry it beside the programs (cmake/Packaging.cmake, and the CI
# workflow's Package step).
#
# Only what a user gets is listed: Catch2 (the tests), CPM and WiX (the build)
# never leave the build machine. The MSVC runtime the Windows installer carries
# is Microsoft's, redistributed under Visual Studio's own terms.
#
# The file's layout is what app/ThirdPartyNotices.h reads: a preamble, then a
# block for each component -
#
#   ==========...   (78 of them)
#   Name: <name>
#   Version: <version>
#   Licence: <licence>
#   Used for: <what for>
#   Home page: <url>
#   ----------...   (78)
#   <the licence texts>
#
# Included from the top-level CMakeLists once every dependency is declared.

set(SOUNDSPLICE_NOTICES_FILE "${CMAKE_BINARY_DIR}/notices/THIRD-PARTY-NOTICES.txt")
string(REPEAT "=" 78 _notices_rule)
string(REPEAT "-" 78 _notices_divider)
string(ASCII 12 _notices_form_feed)
set_property(GLOBAL PROPERTY SOUNDSPLICE_NOTICES "")

#   soundsplice_notice_text(<var> <file> [FROM <text>] [TO <text>] [STRIP <regex>])
#
# Reads a licence from @p file into <var>: all of it, or the part from FROM up
# to (not including) TO, with STRIP's match taken off the start of each line -
# for a licence kept in a source file's comment.
function(soundsplice_notice_text var file)
  cmake_parse_arguments(PARSE_ARGV 2 arg "" "FROM;TO;STRIP" "")
  if(NOT EXISTS "${file}")
    message(FATAL_ERROR "Third-party notices: no licence at ${file}")
  endif()
  file(READ "${file}" text)
  string(REPLACE "\r\n" "\n" text "${text}")
  string(REPLACE "${_notices_form_feed}" "" text "${text}")
  if(DEFINED arg_FROM)
    string(FIND "${text}" "${arg_FROM}" from)
    if(from EQUAL -1)
      message(FATAL_ERROR "Third-party notices: \"${arg_FROM}\" isn't in ${file}")
    endif()
    string(SUBSTRING "${text}" ${from} -1 text)
  endif()
  if(DEFINED arg_TO)
    string(FIND "${text}" "${arg_TO}" to)
    if(to EQUAL -1)
      message(FATAL_ERROR "Third-party notices: \"${arg_TO}\" isn't in ${file}")
    endif()
    string(SUBSTRING "${text}" 0 ${to} text)
  endif()
  if(DEFINED arg_STRIP)
    # Every line, the first included: CMake's ^ anchors only the whole string.
    string(REGEX REPLACE "\n${arg_STRIP}" "\n" text "\n${text}")
  endif()
  string(STRIP "${text}" text)
  set(${var} "${text}" PARENT_SCOPE)
endfunction()

#   soundsplice_notice(NAME <name> [VERSION <version>] LICENCE <licence>
#                      USE <what for> HOME <url> TEXT <var>...)
#
# Adds one component. TEXT names the variables holding its licence texts (from
# soundsplice_notice_text, or set here), shown one after another.
function(soundsplice_notice)
  cmake_parse_arguments(PARSE_ARGV 0 arg "" "NAME;VERSION;LICENCE;USE;HOME" "TEXT")
  foreach(required NAME LICENCE USE HOME TEXT)
    if(NOT DEFINED arg_${required})
      message(FATAL_ERROR "Third-party notices: ${arg_NAME} has no ${required}")
    endif()
  endforeach()
  set(block "\n\n${_notices_rule}\nName: ${arg_NAME}\n")
  if(DEFINED arg_VERSION)
    string(APPEND block "Version: ${arg_VERSION}\n")
  endif()
  string(APPEND block "Licence: ${arg_LICENCE}\nUsed for: ${arg_USE}\nHome page: ${arg_HOME}\n${_notices_divider}\n")
  set(separator "")
  foreach(var IN LISTS arg_TEXT)
    if(NOT DEFINED ${var})
      message(FATAL_ERROR "Third-party notices: ${arg_NAME}'s ${var} is empty")
    endif()
    string(APPEND block "${separator}${${var}}")
    set(separator "\n\n\n")
  endforeach()
  set_property(GLOBAL APPEND_STRING PROPERTY SOUNDSPLICE_NOTICES "${block}\n")
endfunction()

# ---- What the file says first -----------------------------------------------
# SoundSplice's own code is MIT, but the program is built on JUCE 8, whose
# modules are dual-licensed: the AGPLv3, or a commercial JUCE licence (its free
# Starter tier included) that has to be agreed to with Raw Material Software.
# Without that agreement the AGPLv3 is the licence JUCE comes under, and a
# program that includes it is distributed under the AGPLv3 as a whole: hence
# the second paragraph. With a JUCE licence, that paragraph and JUCE's Licence
# line below are the two places to change.
set(_notices_preamble
"SoundSplice ${PROJECT_VERSION}: third-party notices

SoundSplice is built with the software and data below, made by other people. Each is listed with the version used, its licence, what SoundSplice uses it for and where it comes from, followed by its licence as its authors wrote it.

SoundSplice's own code is free under the MIT licence. JUCE, which it is built on, is used under the GNU Affero General Public License version 3 (AGPLv3), so SoundSplice as distributed is covered by the AGPLv3 as a whole: you may copy, change and share it under that licence's terms. Its source, which names each component here at the version used, is at ${PROJECT_HOMEPAGE_URL}.")

# ---- SoundSplice -------------------------------------------------------------
soundsplice_notice_text(_soundsplice "${PROJECT_SOURCE_DIR}/LICENSE")
soundsplice_notice(NAME "SoundSplice" VERSION "${PROJECT_VERSION}" LICENCE "MIT"
  USE "Its own code"
  HOME "${PROJECT_HOMEPAGE_URL}"
  TEXT _soundsplice)

# ---- JUCE, and what it carries ------------------------------------------------
set(_juce_modules "${JUCE_SOURCE_DIR}/modules")
soundsplice_notice_text(_juce "${JUCE_SOURCE_DIR}/LICENSE.md" TO "## The JUCE Framework Dependencies")
soundsplice_notice_text(_agpl "${PROJECT_SOURCE_DIR}/resources/licenses/AGPL-3.0.txt")
soundsplice_notice(NAME "JUCE" VERSION "8.0.14" LICENCE "AGPLv3"
  USE "The windows and controls, the audio devices, VST3, AU and LV2 plugin hosting, and reading and writing most audio files"
  HOME "https://juce.com"
  TEXT _juce _agpl)

soundsplice_notice_text(_flac "${_juce_modules}/juce_audio_formats/codecs/flac/Flac Licence.txt"
  FROM "libFLAC - Free Lossless")
soundsplice_notice(NAME "FLAC" LICENCE "BSD 3-Clause"
  USE "Inside JUCE: reading and writing FLAC"
  HOME "https://xiph.org/flac/"
  TEXT _flac)

soundsplice_notice_text(_vorbis "${_juce_modules}/juce_audio_formats/codecs/oggvorbis/Ogg Vorbis Licence.txt"
  FROM "Copyright (c)")
soundsplice_notice(NAME "libvorbis" VERSION "1.3.7" LICENCE "BSD 3-Clause"
  USE "Inside JUCE: reading and writing Ogg Vorbis"
  HOME "https://xiph.org/vorbis/"
  TEXT _vorbis)

soundsplice_notice_text(_zlib "${_juce_modules}/juce_core/zip/zlib/README" FROM "Copyright notice:")
soundsplice_notice(NAME "zlib" VERSION "1.3.1" LICENCE "zlib"
  USE "Inside JUCE: compression"
  HOME "https://zlib.net"
  TEXT _zlib)

soundsplice_notice_text(_png "${_juce_modules}/juce_graphics/image_formats/pnglib/LICENSE")
soundsplice_notice(NAME "libpng" VERSION "1.6.37" LICENCE "PNG Reference Library License 2"
  USE "Inside JUCE: reading and writing PNG images"
  HOME "http://www.libpng.org/pub/png/libpng.html"
  TEXT _png)

set(_jpeg_credit "This software is based in part on the work of the Independent JPEG Group.")
soundsplice_notice_text(_jpeg "${_juce_modules}/juce_graphics/image_formats/jpglib/README"
  FROM "LEGAL ISSUES\n============" TO "REFERENCES\n==========")
soundsplice_notice(NAME "IJG JPEG library" VERSION "9f" LICENCE "IJG"
  USE "Inside JUCE: reading and writing JPEG images"
  HOME "https://ijg.org"
  TEXT _jpeg_credit _jpeg)

soundsplice_notice_text(_harfbuzz "${_juce_modules}/juce_graphics/fonts/harfbuzz/COPYING")
soundsplice_notice(NAME "HarfBuzz" VERSION "10.1.0" LICENCE "Old MIT"
  USE "Inside JUCE: laying out text"
  HOME "https://harfbuzz.github.io"
  TEXT _harfbuzz)

soundsplice_notice_text(_sheenbidi "${_juce_modules}/juce_graphics/unicode/sheenbidi/LICENSE")
soundsplice_notice(NAME "SheenBidi" LICENCE "Apache 2.0"
  USE "Inside JUCE: laying out right-to-left text"
  HOME "https://github.com/Tehreer/SheenBidi"
  TEXT _sheenbidi)

set(_lv2_sdk "${_juce_modules}/juce_audio_processors_headless/format_types/LV2_SDK")
set(_vst3_trademark "VST is a registered trademark of Steinberg Media Technologies GmbH, registered in Europe and other countries.")
soundsplice_notice_text(_vst3 "${_juce_modules}/juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt"
  FROM "MIT License")
soundsplice_notice(NAME "VST3 SDK" VERSION "3.8.0" LICENCE "MIT"
  USE "Inside JUCE: hosting VST3 plugins"
  HOME "https://github.com/steinbergmedia/vst3sdk"
  TEXT _vst3 _vst3_trademark)

soundsplice_notice_text(_lv2 "${_lv2_sdk}/lv2/COPYING")
soundsplice_notice(NAME "LV2" LICENCE "ISC"
  USE "Inside JUCE: hosting LV2 plugins"
  HOME "https://lv2plug.in"
  TEXT _lv2)
foreach(_lv2_library lilv serd sord sratom)
  soundsplice_notice_text(_lv2_text "${_lv2_sdk}/${_lv2_library}/COPYING")
  soundsplice_notice(NAME "${_lv2_library}" LICENCE "ISC"
    USE "Inside JUCE: hosting LV2 plugins (with zix, by the same author)"
    HOME "https://drobilla.net/software/${_lv2_library}.html"
    TEXT _lv2_text)
endforeach()

# ---- The libraries SoundSplice builds in --------------------------------------
soundsplice_notice_text(_clap "${clap_SOURCE_DIR}/LICENSE")
soundsplice_notice(NAME "CLAP" VERSION "1.2.11" LICENCE "MIT"
  USE "Hosting CLAP plugins"
  HOME "https://github.com/free-audio/clap"
  TEXT _clap)

# The LGPL lets the program link LAME as long as whoever has it can put a
# changed LAME in its place; the source being public is how they can.
set(_lame_relink "SoundSplice is linked with LAME ${SOUNDSPLICE_LAME_VERSION}, unchanged. To run it with a changed LAME, build SoundSplice from its source (${PROJECT_HOMEPAGE_URL}) with your LAME in place of the one cmake/lame.cmake fetches.")
soundsplice_notice_text(_lame "${lame_SOURCE_DIR}/COPYING")
soundsplice_notice(NAME "LAME" VERSION "${SOUNDSPLICE_LAME_VERSION}" LICENCE "LGPL 2 or later"
  USE "Writing MP3"
  HOME "https://lame.sourceforge.io"
  TEXT _lame_relink _lame)

soundsplice_notice_text(_ogg "${ogg_SOURCE_DIR}/COPYING")
soundsplice_notice(NAME "libogg" VERSION "1.3.6" LICENCE "BSD 3-Clause"
  USE "The container Opus files come in"
  HOME "https://xiph.org/ogg/"
  TEXT _ogg)

soundsplice_notice_text(_opus "${opus_SOURCE_DIR}/COPYING")
soundsplice_notice(NAME "Opus" VERSION "1.5.2" LICENCE "BSD 3-Clause"
  USE "Reading and writing Opus"
  HOME "https://opus-codec.org"
  TEXT _opus)

soundsplice_notice_text(_opusfile "${opusfile_SOURCE_DIR}/COPYING")
soundsplice_notice(NAME "opusfile" VERSION "0.12" LICENCE "BSD 3-Clause"
  USE "Reading Opus files"
  HOME "https://opus-codec.org"
  TEXT _opusfile)

soundsplice_notice_text(_wavpack "${WavPack_SOURCE_DIR}/COPYING")
soundsplice_notice(NAME "WavPack" VERSION "5.8.1" LICENCE "BSD 3-Clause"
  USE "Reading and writing WavPack"
  HOME "https://www.wavpack.com"
  TEXT _wavpack)

# Linked into the Linux programs only (soundsplice_use_aac_encoder).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  soundsplice_notice_text(_aac_notice "${voaacenc_SOURCE_DIR}/NOTICE")
  soundsplice_notice_text(_aac "${voaacenc_SOURCE_DIR}/COPYING")
  soundsplice_notice(NAME "vo-aacenc" VERSION "0.1.3" LICENCE "Apache 2.0"
    USE "Writing M4A"
    HOME "https://github.com/mstorsjo/vo-aacenc"
    TEXT _aac_notice _aac)
endif()

soundsplice_notice_text(_stretch "${signalsmith_stretch_SOURCE_DIR}/LICENSE.txt")
soundsplice_notice(NAME "Signalsmith Stretch" VERSION "57b93f4 (January 2026)" LICENCE "MIT"
  USE "Time-stretching and pitch-shifting"
  HOME "https://signalsmith-audio.co.uk/code/stretch/"
  TEXT _stretch)

soundsplice_notice_text(_linear "${signalsmith_linear_SOURCE_DIR}/LICENSE.txt")
soundsplice_notice(NAME "Signalsmith Linear" VERSION "0.3.1" LICENCE "MIT"
  USE "The FFTs Signalsmith Stretch runs on"
  HOME "https://github.com/Signalsmith-Audio/linear"
  TEXT _linear)

soundsplice_notice_text(_lua "${lua_SOURCE_DIR}/src/lua.h"
  FROM "* Copyright (C)" TO "\n******" STRIP "\\* ?")
soundsplice_notice(NAME "Lua" VERSION "5.4.7" LICENCE "MIT"
  USE "Scripting"
  HOME "https://www.lua.org"
  TEXT _lua)

soundsplice_notice_text(_rnnoise "${rnnoise_SOURCE_DIR}/COPYING")
soundsplice_notice(NAME "RNNoise" VERSION "0.2" LICENCE "BSD 3-Clause"
  USE "AI speech enhancement, with its trained model"
  HOME "https://github.com/xiph/rnnoise"
  TEXT _rnnoise)

soundsplice_notice_text(_whisper "${whisper_SOURCE_DIR}/LICENSE")
soundsplice_notice(NAME "whisper.cpp" VERSION "1.9.4" LICENCE "MIT"
  USE "Transcription, with the ggml library it carries"
  HOME "https://github.com/ggml-org/whisper.cpp"
  TEXT _whisper)

# Beside the program, not in it, and only where there's a build of it
# (cmake/onnxruntime.cmake), with its own notices for what it's built from.
if(SOUNDSPLICE_ONNXRUNTIME_FILE)
  soundsplice_notice_text(_ort "${onnxruntime_SOURCE_DIR}/LICENSE")
  set(_ort_more "ONNX Runtime's own third-party notices come with it, as onnxruntime-ThirdPartyNotices.txt.")
  soundsplice_notice(NAME "ONNX Runtime" VERSION "${_ort_version}" LICENCE "MIT"
    USE "Stem separation"
    HOME "https://onnxruntime.ai"
    TEXT _ort _ort_more)
endif()

set(_kemar "Head-related impulse responses of a KEMAR dummy head, measured by Bill Gardner and Keith Martin at the MIT Media Lab in 1994: the diffuse-field equalised set. The MIT Media Lab provides them without any usage restrictions, and asks that their authors be cited:

Bill Gardner and Keith Martin, \"HRTF Measurements of a KEMAR Dummy-Head Microphone\", MIT Media Lab Perceptual Computing Technical Report #280, May 1994.")
soundsplice_notice(NAME "MIT KEMAR HRTF measurements" VERSION "1994" LICENCE "No restrictions; cite the authors"
  USE "Binaural monitoring"
  HOME "https://sound.media.mit.edu/resources/KEMAR/"
  TEXT _kemar)

# ---- The file ----------------------------------------------------------------
# Rewritten only when it changes, so configuring again doesn't rebuild the app.
get_property(_notices_blocks GLOBAL PROPERTY SOUNDSPLICE_NOTICES)
file(WRITE "${SOUNDSPLICE_NOTICES_FILE}.new" "${_notices_preamble}\n${_notices_blocks}")
file(COPY_FILE "${SOUNDSPLICE_NOTICES_FILE}.new" "${SOUNDSPLICE_NOTICES_FILE}" ONLY_IF_DIFFERENT)
file(REMOVE "${SOUNDSPLICE_NOTICES_FILE}.new")

# Embedded in the app, for Help > Third-Party Licences (app/ThirdPartyNotices.h).
juce_add_binary_data(soundsplice_notices
  HEADER_NAME SoundSpliceNotices.h
  NAMESPACE soundsplice_notices
  SOURCES "${SOUNDSPLICE_NOTICES_FILE}")
