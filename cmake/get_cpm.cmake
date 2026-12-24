# Bootstraps CPM.cmake — a tiny dependency manager built on CMake's FetchContent.
# https://github.com/cpm-cmake/CPM.cmake
#
# On first configure this downloads a pinned CPM release and caches it. Set the
# CPM_SOURCE_CACHE environment variable (CI does) to share downloaded sources
# (JUCE, Catch2, ...) across build trees so they aren't re-fetched every time.

set(CPM_DOWNLOAD_VERSION 0.40.2)
# The SHA-256 CPM publishes for this release (its get_cpm.cmake's CPM_HASH_SUM).
set(CPM_HASH_SUM "c8cdc32c03816538ce22781ed72964dc864b2a34a310d3b7104812a5ca2d835d")

if(CPM_SOURCE_CACHE)
  set(CPM_DOWNLOAD_LOCATION "${CPM_SOURCE_CACHE}/cpm/CPM_${CPM_DOWNLOAD_VERSION}.cmake")
elseif(DEFINED ENV{CPM_SOURCE_CACHE})
  set(CPM_DOWNLOAD_LOCATION "$ENV{CPM_SOURCE_CACHE}/cpm/CPM_${CPM_DOWNLOAD_VERSION}.cmake")
else()
  set(CPM_DOWNLOAD_LOCATION "${CMAKE_BINARY_DIR}/cmake/CPM_${CPM_DOWNLOAD_VERSION}.cmake")
endif()

get_filename_component(CPM_DOWNLOAD_LOCATION "${CPM_DOWNLOAD_LOCATION}" ABSOLUTE)

# Checked every configure, not only on first download: a copy already in the
# cache that matches is kept (so offline rebuilds work); one that doesn't is
# fetched again, and the configure stops if that doesn't match either.
file(DOWNLOAD
  "https://github.com/cpm-cmake/CPM.cmake/releases/download/v${CPM_DOWNLOAD_VERSION}/CPM.cmake"
  "${CPM_DOWNLOAD_LOCATION}"
  EXPECTED_HASH SHA256=${CPM_HASH_SUM}
  STATUS _cpm_download_status)
list(GET _cpm_download_status 0 _cpm_download_code)
if(NOT _cpm_download_code EQUAL 0)
  message(FATAL_ERROR "Failed to download CPM.cmake: ${_cpm_download_status}")
endif()

include("${CPM_DOWNLOAD_LOCATION}")
