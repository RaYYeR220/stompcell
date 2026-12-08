cmake_minimum_required(VERSION 3.22)
project(stompcell VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

option(SC_BUILD_TESTS "Build the test suite" ON)
option(SC_BUILD_TOOLS "Build host tools (sc-render)" ON)

set(SC_WARN -Wall -Wextra -Wno-unused-parameter)
set(SC_IS_QNX OFF)
if(CMAKE_SYSTEM_NAME STREQUAL "QNX")
  set(SC_IS_QNX ON)
endif()

# Where tests find their data: the source tree on the host, the installed
# tree on a QNX target.
if(SC_IS_QNX)
  set(SC_INSTALL_ROOT "/data/stompcell" CACHE STRING "Install root on the target")
  set(SC_TEST_DATA_DIR "${SC_INSTALL_ROOT}/tests/data")
  set(SC_ASSETS_DIR "${SC_INSTALL_ROOT}/assets")
else()
  set(SC_TEST_DATA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/tests/data")
  set(SC_ASSETS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/assets")
endif()

# --- third party: NAM A2 engines (MIT, TONE3000) -----------------------------
add_library(sc_nam_a2 STATIC
  third_party/nam_a2/nam_a2lite.c
  third_party/nam_a2/nam_a2full.c
  third_party/nam_a2/namb_reader.c)
target_include_directories(sc_nam_a2 PUBLIC third_party/nam_a2)
target_compile_definitions(sc_nam_a2 PUBLIC
  NAM_A2LITE_BLOCK_HINT=64 NAM_A2FULL_BLOCK_HINT=64)
target_compile_options(sc_nam_a2 PRIVATE -O3)
target_link_libraries(sc_nam_a2 PUBLIC m)

# --- third party: kissfft (BSD-3-Clause) --------------------------------------
add_library(sc_kissfft STATIC
  third_party/kissfft/kiss_fft.c
  third_party/kissfft/kiss_fftr.c)
target_include_directories(sc_kissfft PUBLIC third_party/kissfft)
target_compile_definitions(sc_kissfft PUBLIC kiss_fft_scalar=float)
target_compile_options(sc_kissfft PRIVATE -O3)

# --- stompcell DSP + core ----------------------------------------------------
add_library(sc_dsp STATIC
  dsp/amp.c
  dsp/gate.c
  dsp/fir.c
  dsp/conv.c
  dsp/delay.c
  dsp/reverb.c
  dsp/safety.c
  dsp/util.c
  core/fsm.c
  core/conductor.c
  core/wav.c
  core/preset.c
  core/stages.c
  core/chain.c
  core/render.c)
target_include_directories(sc_dsp PUBLIC include)
target_link_libraries(sc_dsp PUBLIC sc_nam_a2 sc_kissfft m)
target_compile_options(sc_dsp PRIVATE ${SC_WARN})

if(SC_BUILD_TOOLS)
  add_executable(sc-render tools/render.c)
  target_link_libraries(sc-render PRIVATE sc_dsp)
  target_compile_options(sc-render PRIVATE ${SC_WARN})
endif()

# --- QNX target: spine, cells, control ---------------------------------------
if(SC_IS_QNX)
  add_library(sc_qnx STATIC qnx/common/sc_shm.c)
  target_include_directories(sc_qnx PUBLIC qnx/common)
  target_link_libraries(sc_qnx PUBLIC sc_dsp)
  target_compile_options(sc_qnx PRIVATE ${SC_WARN})

  add_executable(stompcell-cell qnx/cell/cell.c)
  target_link_libraries(stompcell-cell PRIVATE sc_qnx)
  target_compile_options(stompcell-cell PRIVATE ${SC_WARN})

  add_executable(stompcell-spine
    qnx/spine/spine.c
    qnx/spine/rt.c
    qnx/spine/admin.c
    qnx/spine/live.c)
  target_link_libraries(stompcell-spine PRIVATE sc_qnx)
  target_compile_options(stompcell-spine PRIVATE ${SC_WARN})
  include(CheckIncludeFile)
  check_include_file(alsa/asoundlib.h SC_HAVE_ALSA_H)
  if(SC_HAVE_ALSA_H)
    target_compile_definitions(stompcell-spine PRIVATE SC_HAVE_ALSA)
    target_link_libraries(stompcell-spine PRIVATE asound)
  endif()

  add_executable(stompcell-ctl qnx/ctl/ctl.c)
  target_link_libraries(stompcell-ctl PRIVATE sc_qnx)
  target_compile_options(stompcell-ctl PRIVATE ${SC_WARN})

  add_executable(sc-timerprobe qnx/tools/timerprobe.c)
  target_compile_options(sc-timerprobe PRIVATE ${SC_WARN})

  install(TARGETS stompcell-spine stompcell-cell stompcell-ctl sc-render sc-timerprobe RUNTIME DESTINATION bin)
endif()

if(SC_BUILD_TESTS)
  enable_testing()
  function(sc_test name)
    add_executable(test_${name} tests/test_${name}.c ${ARGN})
    target_link_libraries(test_${name} PRIVATE sc_dsp)
    target_include_directories(test_${name} PRIVATE tests)
    target_compile_definitions(test_${name} PRIVATE
      SC_TEST_DATA="${SC_TEST_DATA_DIR}"
      SC_ASSETS="${SC_ASSETS_DIR}")
    add_test(NAME ${name} COMMAND test_${name})
    if(SC_IS_QNX)
      install(TARGETS test_${name} RUNTIME DESTINATION tests)
    endif()
  endfunction()
  sc_test(amp)
  sc_test(dsp)
  sc_test(conductor tests/sim_cells.c)
  sc_test(render)
endif()
