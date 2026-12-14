# Standalone build of the DSP tests and the offline renderer (no OBS needed):
#   cmake -S tests -B build_tests && cmake --build build_tests --config Release
#   ctest --test-dir build_tests -C Release
cmake_minimum_required(VERSION 3.28...3.30)

project(schnusky-natural-pitch-dsp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(DSP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../src/audio")

add_library(
  snp-dsp
  STATIC
  "${DSP_DIR}/dynamics.cpp"
  "${DSP_DIR}/pitch-detector-yin.cpp"
  "${DSP_DIR}/psola-shifter.cpp"
  "${DSP_DIR}/voicing-detector.cpp"
  "${DSP_DIR}/saturator.cpp"
  "${DSP_DIR}/stretch-shifter.cpp"
  "${DSP_DIR}/voice-engine.cpp"
)
target_include_directories(snp-dsp PUBLIC "${DSP_DIR}")
target_include_directories(
  snp-dsp
  SYSTEM
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../third-party/signalsmith-stretch/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/../third-party/signalsmith-linear/include"
)
if(MSVC)
  target_compile_options(snp-dsp PUBLIC /W4)
else()
  target_compile_options(snp-dsp PUBLIC -Wall -Wextra)
endif()

add_executable(dsp-tests dsp/dsp-tests.cpp ../src/ui/editor/formant-analyzer.cpp)
find_package(Threads REQUIRED)
target_link_libraries(dsp-tests PRIVATE snp-dsp Threads::Threads)

add_executable(offline-render ../tools/offline-render/main.cpp)
target_link_libraries(offline-render PRIVATE snp-dsp)
if(MSVC)
  target_compile_definitions(offline-render PRIVATE _CRT_SECURE_NO_WARNINGS)
endif()

enable_testing()
add_test(NAME dsp COMMAND dsp-tests)
