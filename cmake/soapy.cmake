# SPDX-License-Identifier: GPL-2.0-only
# Optional SoapySDR driver module "wsdr" (src/soapy/SoapyWsdr.cpp). Opt-in, because a MODULE needs
# position-independent code in wsdrcore, iqdsp and devourer, which rebuilds them:
#   cmake -S . -B build-soapy -DWSDR_SOAPY=ON && cmake --build build-soapy -j --target wsdrSupport
#   SOAPY_SDR_PLUGIN_PATH=$PWD/build-soapy SoapySDRUtil --find=driver=wsdr
option(WSDR_SOAPY "Build the SoapySDR module (libwsdrSupport.so)" OFF)
if(NOT WSDR_SOAPY)
  return()
endif()

find_package(SoapySDR CONFIG)
if(NOT SoapySDR_FOUND)
  message(WARNING "WSDR_SOAPY=ON but SoapySDR was not found (apt: libsoapysdr-dev); skipping the module")
  return()
endif()
find_package(Threads REQUIRED)

set_target_properties(devourer wsdrcore iqdsp PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(COMMAND SOAPY_SDR_MODULE_UTIL)
  SOAPY_SDR_MODULE_UTIL(
    TARGET wsdrSupport
    SOURCES ${CMAKE_CURRENT_SOURCE_DIR}/src/soapy/SoapyWsdr.cpp
    LIBRARIES wsdrcore iqdsp Threads::Threads)
else()
  add_library(wsdrSupport MODULE ${CMAKE_CURRENT_SOURCE_DIR}/src/soapy/SoapyWsdr.cpp)
  target_link_libraries(wsdrSupport PRIVATE wsdrcore iqdsp Threads::Threads SoapySDR)
  set_target_properties(wsdrSupport PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
endif()
# -Wno-cpp: SoapySDR headers include <ciso646> (deprecated in C++20); -fno-math-errno: as iqdsp's (CMakeLists.txt)
target_compile_options(wsdrSupport PRIVATE -Wall -Wextra -Wno-cpp -fno-math-errno)
# Keep devourer/wsdrcore symbols private to the module (other Soapy modules share the process).
# GNU ld only; macOS ld64 rejects it and its two-level namespace already keeps module symbols apart.
if(NOT APPLE)
  target_link_options(wsdrSupport PRIVATE -Wl,--exclude-libs,ALL)
endif()

# The CyberEther demo that looks for ExpressLRS (examples/cyberether): its decoder as a library for CyberEther's Python block
find_package(PkgConfig)
if(PkgConfig_FOUND)
  pkg_check_modules(FFTW3F IMPORTED_TARGET fftw3f)
endif()
if(FFTW3F_FOUND)
  set(_demo ${CMAKE_CURRENT_SOURCE_DIR}/examples/cyberether)
  add_library(elrs_view SHARED ${_demo}/elrs_view.cpp ${_demo}/elrs/elrs.cpp)
  target_link_libraries(elrs_view PRIVATE PkgConfig::FFTW3F Threads::Threads)
  target_compile_options(elrs_view PRIVATE -O3 -fcx-limited-range -Wall -Wextra)
  add_executable(elrs_view_test ${_demo}/elrs_view_test.cpp) # offline: made packets through the library
  target_link_libraries(elrs_view_test elrs_view)
else()
  message(STATUS "fftw3f not found (apt: libfftw3-dev): no elrs_view, the library of examples/cyberether's ExpressLRS demo")
endif()
