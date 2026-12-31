# SPDX-License-Identifier: GPL-2.0-only
# waybeam-sdr host tools. Builds devourer (OpenIPC/devourer, GPL-2.0) as a subproject for chip bring-up,
# and assembles the on-chip MIPS16e2 programs with GNU binutils (apt: binutils-mipsel-linux-gnu).
cmake_minimum_required(VERSION 3.21)
project(wsdr C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(PROJECT_IS_TOP_LEVEL AND NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# devourer: the pinned submodule (external/devourer) unless DEVOURER_DIR points elsewhere.
set(_wsdr_devourer ${CMAKE_CURRENT_SOURCE_DIR}/external/devourer)
if(NOT EXISTS ${_wsdr_devourer}/CMakeLists.txt)
  set(_wsdr_devourer "$ENV{HOME}/dev/snokvist/devourer")
endif()
set(DEVOURER_DIR "${_wsdr_devourer}" CACHE PATH "devourer source tree")
message(STATUS "waybeam-sdr: devourer from ${DEVOURER_DIR}")
# Only the dies this project targets: 8822B (Jaguar2), 8822C / 8822E (Jaguar3).
foreach(opt JAGUAR1 8814 JAGUAR2_8821C 8733B KESTREL_8852B KESTREL_8852C)
  set(DEVOURER_${opt} OFF CACHE BOOL "" FORCE)
endforeach()
foreach(opt JAGUAR2_8822B JAGUAR3_8822C JAGUAR3_8822E)
  set(DEVOURER_${opt} ON CACHE BOOL "" FORCE)
endforeach()
# The MT7921AU (USB): devourer starts it, src/mt7921u/ does the rest, without a kernel module
set(_wsdr_mt7921u OFF)
if(CMAKE_SYSTEM_NAME MATCHES "^(Linux|Android)$" AND EXISTS ${DEVOURER_DIR}/src/mt7921u/include/mt7921u/mt7921u.h)
  set(_wsdr_mt7921u ON)
endif()
option(WSDR_MT7921U "MediaTek MT7921AU USB adapters" ${_wsdr_mt7921u})
if(WSDR_MT7921U)
  set(DEVOURER_MT7921U ON CACHE BOOL "" FORCE)
endif()
# The PCIe cards without the kernel module: devourer's src/mt7921 over vfio-pci
set(_wsdr_mt_vfio OFF)
if(WSDR_MT7921U AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND EXISTS ${DEVOURER_DIR}/src/mt7921/PcieBus.h)
  file(STRINGS ${DEVOURER_DIR}/src/mt7921/PcieBus.h _wsdr_programs REGEX "bool loader_told") # (one that can start a program on them, and end it safely)
  if(_wsdr_programs)
    set(_wsdr_mt_vfio ON)
  endif()
endif()
option(WSDR_MT_VFIO "MediaTek PCIe cards through vfio-pci, without the kernel module" ${_wsdr_mt_vfio})
if(WSDR_MT_VFIO AND NOT WSDR_MT7921U)
  message(STATUS "waybeam-sdr: WSDR_MT_VFIO needs WSDR_MT7921U, so it is off")
  set(WSDR_MT_VFIO OFF)
endif()
if(WSDR_MT_VFIO)
  set(DEVOURER_MT7921 ON CACHE BOOL "" FORCE)
endif()
add_subdirectory(${DEVOURER_DIR} devourer EXCLUDE_FROM_ALL)

# ---- on-chip programs: foo.S -> foo.bin (linked at the chip's load address) -> fw/foo.h (C array) ----
# 8822B programs run at IMEM 0x80000230 (after the vendor prologue); 8822C programs at 0x8003003c (after
# the vendor IMEM entry stub, src/cpu8822c.h).
find_program(MIPS_AS mipsel-linux-gnu-as REQUIRED)
find_program(MIPS_LD mipsel-linux-gnu-ld REQUIRED)
find_program(MIPS_OBJCOPY mipsel-linux-gnu-objcopy REQUIRED)
find_program(XXD xxd REQUIRED)
set(WSDR_FW_OUT ${CMAKE_CURRENT_BINARY_DIR}/fw)
file(MAKE_DIRECTORY ${WSDR_FW_OUT})
set(WSDR_FW_HEADERS)
function(wsdr_add_fw name text_addr)
  set(src ${CMAKE_CURRENT_SOURCE_DIR}/src/fw/${name}.S)
  add_custom_command(
    OUTPUT ${WSDR_FW_OUT}/${name}.h
    COMMAND ${MIPS_AS} -EL -march=mips32r2 -mips16 -mmips16e2 ${src} -o ${WSDR_FW_OUT}/${name}.o
    COMMAND ${MIPS_LD} -EL -Ttext=${text_addr} -e _start -o ${WSDR_FW_OUT}/${name}.elf ${WSDR_FW_OUT}/${name}.o
    COMMAND ${MIPS_OBJCOPY} -O binary -j .text ${WSDR_FW_OUT}/${name}.elf ${WSDR_FW_OUT}/${name}.bin
    COMMAND ${CMAKE_COMMAND} -E chdir ${WSDR_FW_OUT} ${XXD} -i ${name}.bin ${name}.h
    DEPENDS ${src}
    COMMENT "MIPS16e2 ${name} @ ${text_addr}")
  set(WSDR_FW_HEADERS ${WSDR_FW_HEADERS} ${WSDR_FW_OUT}/${name}.h PARENT_SCOPE)
endfunction()
foreach(fw elrstx8822b seq8822b marker8822b c2hbench8822b latime8822b packbench8822b shipbench8822b stream8822b txbench8822b tx914sweep8822b txfsk8822b txlok8822b txvid8822b)
  wsdr_add_fw(${fw} 0x80000230)
endforeach()
foreach(fw marker8822c c2hbench8822c latime8822c stream8822c rfrate8822c)
  wsdr_add_fw(${fw} 0x8003003c)
endforeach()
if(PROJECT_IS_TOP_LEVEL)
  add_custom_target(wsdr_fw ALL DEPENDS ${WSDR_FW_HEADERS})
else()
  add_custom_target(wsdr_fw DEPENDS ${WSDR_FW_HEADERS})
endif()

# ---- the receive core: both chips (8822B and 8822C streamers), consumed by the tools and by apps ----
add_library(wsdrcore STATIC src/rtlreg.cpp src/session.cpp src/la88xx.cpp src/cpu88xx.cpp src/c2h88xx.cpp
            src/stream88xx.cpp src/cpu8822c.cpp src/stream_cu.cpp src/receiver.cpp src/receiver_mt7922.cpp src/usbmode.cpp src/recording.cpp
            src/vtx.cpp src/ntsc_compose.cpp)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_sources(wsdrcore PRIVATE src/cyw43.cpp) # the CYW43439 on SDIO (cypress/)
  target_sources(wsdrcore PRIVATE src/aic8800.cpp src/receiver_aic8800.cpp) # the AIC8800D80 on SDIO (aic8800/)
else()
  target_sources(wsdrcore PRIVATE src/receiver_no_aic8800.cpp)
endif()
target_include_directories(wsdrcore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src ${DEVOURER_DIR}/examples/common
                           ${WSDR_FW_OUT})
target_link_libraries(wsdrcore PUBLIC devourer)
add_dependencies(wsdrcore wsdr_fw)
target_compile_options(wsdrcore PRIVATE -Wall -Wextra)
if(WSDR_MT7921U)
  # the kernel module's own tuning, gain and bring-up, over src/mt7921u/kernel instead of the kernel
  set(_mt_driver mediatek/driver/sdr_mcu.c mediatek/driver/sdr_rf.c
      src/mt7921u/tx.c) # (sdr_tx.c is in there)
  target_sources(wsdrcore PRIVATE src/mt7921u/card.cpp ${_mt_driver})
  set_source_files_properties(${_mt_driver} PROPERTIES COMPILE_OPTIONS "-std=gnu11;-Wno-sign-compare;-Wno-unused-parameter")
  set_source_files_properties(src/mt7921u/card.cpp ${_mt_driver} PROPERTIES
    INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/src/mt7921u/kernel;${DEVOURER_DIR}/src;${DEVOURER_DIR}/src/mt7921u/include")
  target_compile_definitions(wsdrcore PRIVATE WSDR_HAVE_MT7921U=1 $<$<BOOL:${WSDR_MT_VFIO}>:WSDR_HAVE_MT_VFIO=1>)
endif()

find_package(Threads REQUIRED)
add_library(iqdsp STATIC src/iqdsp.cpp src/txshape.cpp)
target_include_directories(iqdsp PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
# -fno-math-errno: else lrint, twice a sample (to_u8), is a libm call instead of one instruction
target_compile_options(iqdsp PRIVATE -Wall -Wextra -fno-math-errno)

# Tools, tests and the Soapy module only when this is the top-level project.
if(NOT PROJECT_IS_TOP_LEVEL)
  return()
endif()

add_executable(wsdr_probe src/wsdr_probe.cpp)
target_link_libraries(wsdr_probe wsdrcore)
add_library(pk48 SHARED src/pk48.cpp) # the pk48 reader's decoder (tools/pk48.py)

add_executable(wsdr_txprobe src/wsdr_txprobe.cpp)
target_link_libraries(wsdr_txprobe wsdrcore)
add_executable(wsdr_vtx src/wsdr_vtx.cpp) # experimental analog video TX (src/vtx.h)
target_link_libraries(wsdr_vtx wsdrcore)

add_executable(wsdr_rxtest src/wsdr_rxtest.cpp)
target_link_libraries(wsdr_rxtest wsdrcore iqdsp)
if(WSDR_MT_VFIO)
  add_executable(mt_guard_test EXCLUDE_FROM_ALL src/mt7921u/guard_test.cpp)
  target_compile_definitions(mt_guard_test PRIVATE WSDR_HAVE_MT7921U=1 WSDR_HAVE_MT_VFIO=1)
  target_include_directories(mt_guard_test PRIVATE src/mt7921u/kernel ${DEVOURER_DIR}/src ${DEVOURER_DIR}/src/mt7921u/include)
  target_link_libraries(mt_guard_test wsdrcore iqdsp)
  add_executable(mt_fault_test EXCLUDE_FROM_ALL src/mt7921u/fault_test.cpp)
  target_compile_definitions(mt_fault_test PRIVATE WSDR_HAVE_MT7921U=1 WSDR_HAVE_MT_VFIO=1)
  target_include_directories(mt_fault_test PRIVATE src/mt7921u/kernel ${DEVOURER_DIR}/src ${DEVOURER_DIR}/src/mt7921u/include)
  target_link_libraries(mt_fault_test wsdrcore iqdsp)
  add_executable(mt_half_test EXCLUDE_FROM_ALL src/mt7921u/half_test.cpp)
  target_compile_definitions(mt_half_test PRIVATE WSDR_HAVE_MT7921U=1 WSDR_HAVE_MT_VFIO=1)
  target_include_directories(mt_half_test PRIVATE src/mt7921u/kernel ${DEVOURER_DIR}/src ${DEVOURER_DIR}/src/mt7921u/include)
  target_link_libraries(mt_half_test wsdrcore iqdsp)
  add_executable(wsdr_mtcard src/wsdr_mtcard.cpp) # the card for mediatek/tools/sdr_tx.py and tx_null.py, without the module
  target_link_libraries(wsdr_mtcard wsdrcore Threads::Threads)
endif()
add_executable(wsdr_txtest EXCLUDE_FROM_ALL src/wsdr_txtest.cpp) # TRANSMITS: a tone or packets from a MediaTek card
target_link_libraries(wsdr_txtest wsdrcore)
add_executable(wsdr_hop src/wsdr_hop.cpp) # fast-retune-probe: sweep-step timing (FINDINGS)
target_link_libraries(wsdr_hop wsdrcore Threads::Threads)
add_executable(wsdr_tone EXCLUDE_FROM_ALL src/wsdr_tone.cpp) # TRANSMITS: a carrier to measure with
target_link_libraries(wsdr_tone wsdrcore Threads::Threads)
target_include_directories(wsdr_tone PRIVATE ${DEVOURER_DIR}/src)
add_executable(wsdr_seq EXCLUDE_FROM_ALL src/wsdr_seq.cpp) # hops by the chip's own CPU
target_link_libraries(wsdr_seq wsdrcore Threads::Threads)
add_executable(wsdr_usbmode src/wsdr_usbmode.cpp)
target_link_libraries(wsdr_usbmode wsdrcore)

add_executable(recording_test src/recording_test.cpp) # offline: every recording format, read back
target_link_libraries(recording_test wsdrcore)
add_executable(run_clock_test src/run_clock_test.cpp) # offline: the Soapy module's time stamps
target_link_libraries(run_clock_test wsdrcore)
add_executable(txshape_test src/txshape_test.cpp) # offline: the transmitter's rate conversion
target_link_libraries(txshape_test iqdsp)
add_executable(halve_test src/halve_test.cpp) # offline: the MediaTek cards' slower receive rates
target_include_directories(halve_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_executable(gain_track_test src/gain_track_test.cpp) # offline: which gain a bank had, on the MediaTek cards
target_include_directories(gain_track_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_executable(mt_words_test src/mt_words_test.cpp) # offline: the MediaTek cards' words into banks
target_include_directories(mt_words_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_executable(aic8800_unpack_test src/aic8800_unpack_test.cpp) # offline: the AIC8800D80's 4+4 bits to 8-bit I Q
target_include_directories(aic8800_unpack_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
add_executable(iqdsp_test src/iqdsp_test.cpp)
target_link_libraries(iqdsp_test iqdsp)

add_executable(wsdr_cyw43 src/wsdr_cyw43.cpp) # the CYW43439: record, test the stream (cypress/)
target_link_libraries(wsdr_cyw43 wsdrcore Threads::Threads)

add_executable(wsdr_aic8800 src/wsdr_aic8800.cpp) # the AIC8800D80: record, test the stream (aic8800/)
target_link_libraries(wsdr_aic8800 wsdrcore Threads::Threads)

add_executable(wsdr_tcp src/wsdr_tcp.cpp)
target_link_libraries(wsdr_tcp wsdrcore iqdsp Threads::Threads)

# 8822C (8812CU) custom-code tools (cmake/cu.cmake).
include(cmake/cu.cmake OPTIONAL)

# Optional SoapySDR driver module (cmake/soapy.cmake builds it when SoapySDR is found).
include(cmake/soapy.cmake OPTIONAL)
