# The AAC encoder for M4A export where the system has none: Linux
# (engine/AudioFormats.cpp, writeM4aPortable). VisualOn's, from Android by way
# of opencore-amr, Apache-2.0 - the one dependency here that isn't BSD or MIT,
# chosen for this on 2026-12-20. Its own NOTICE and licence go with a build
# that links it (the Linux package, .github/workflows/ci.yml).
#
#   vo-aacenc 0.1.3   Apache-2.0   https://github.com/mstorsjo/vo-aacenc
#
# Plain C with an autotools build, so its sources are compiled here, as
# opusfile's are; the ARM assembly is left out (the C does the same). It's
# built everywhere but linked only where soundsplice_use_aac_encoder says:
# Linux's app and tools, and the GUI tests on every platform, so Windows can
# check what it writes with the system's own decoder.

CPMAddPackage(
  NAME voaacenc
  GITHUB_REPOSITORY mstorsjo/vo-aacenc
  GIT_TAG v0.1.3
  DOWNLOAD_ONLY YES)

set(_voaacenc_src "${voaacenc_SOURCE_DIR}/aacenc/src")
add_library(soundsplice_voaacenc STATIC
  "${voaacenc_SOURCE_DIR}/common/cmnMemory.c"
  "${voaacenc_SOURCE_DIR}/aacenc/basic_op/basicop2.c"
  "${voaacenc_SOURCE_DIR}/aacenc/basic_op/oper_32b.c"
  "${_voaacenc_src}/aac_rom.c"
  "${_voaacenc_src}/aacenc.c"
  "${_voaacenc_src}/aacenc_core.c"
  "${_voaacenc_src}/adj_thr.c"
  "${_voaacenc_src}/band_nrg.c"
  "${_voaacenc_src}/bit_cnt.c"
  "${_voaacenc_src}/bitbuffer.c"
  "${_voaacenc_src}/bitenc.c"
  "${_voaacenc_src}/block_switch.c"
  "${_voaacenc_src}/channel_map.c"
  "${_voaacenc_src}/dyn_bits.c"
  "${_voaacenc_src}/grp_data.c"
  "${_voaacenc_src}/interface.c"
  "${_voaacenc_src}/line_pe.c"
  "${_voaacenc_src}/memalign.c"
  "${_voaacenc_src}/ms_stereo.c"
  "${_voaacenc_src}/pre_echo_control.c"
  "${_voaacenc_src}/psy_configuration.c"
  "${_voaacenc_src}/psy_main.c"
  "${_voaacenc_src}/qc_main.c"
  "${_voaacenc_src}/quantize.c"
  "${_voaacenc_src}/sf_estim.c"
  "${_voaacenc_src}/spreading.c"
  "${_voaacenc_src}/stat_bits.c"
  "${_voaacenc_src}/tns.c"
  "${_voaacenc_src}/transform.c")
add_library(voaacenc::voaacenc ALIAS soundsplice_voaacenc)
target_include_directories(soundsplice_voaacenc
  PRIVATE "${voaacenc_SOURCE_DIR}/aacenc/inc" "${voaacenc_SOURCE_DIR}/aacenc/basic_op"
  SYSTEM PUBLIC "${voaacenc_SOURCE_DIR}/common/include")
# Third-party C: see cmake/lame.cmake.
target_compile_options(soundsplice_voaacenc PRIVATE -w)
set_target_properties(soundsplice_voaacenc PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Links the encoder into @p target and says so to its sources
# (SOUNDSPLICE_VOAACENC), where it's wanted: on Linux always, elsewhere only
# with ALWAYS. With NOTICES, its NOTICE and licence go beside the executable
# after each build, as vo-aacenc-*.txt, for the package to carry.
function(soundsplice_use_aac_encoder target)
  cmake_parse_arguments(PARSE_ARGV 1 _aac "ALWAYS;NOTICES" "" "")
  if(NOT (CMAKE_SYSTEM_NAME STREQUAL "Linux" OR _aac_ALWAYS))
    return()
  endif()
  target_link_libraries(${target} PRIVATE voaacenc::voaacenc)
  target_compile_definitions(${target} PRIVATE SOUNDSPLICE_VOAACENC=1)
  if(_aac_NOTICES)
    add_custom_command(TARGET ${target} POST_BUILD
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${voaacenc_SOURCE_DIR}/NOTICE"
              "$<TARGET_FILE_DIR:${target}>/vo-aacenc-NOTICE.txt"
      COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${voaacenc_SOURCE_DIR}/COPYING"
              "$<TARGET_FILE_DIR:${target}>/vo-aacenc-COPYING.txt"
      VERBATIM)
  endif()
endfunction()
