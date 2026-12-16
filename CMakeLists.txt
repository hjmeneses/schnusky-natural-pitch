cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)

project(${_name} VERSION ${_version})

option(ENABLE_EDITOR "Build the optional Qt6 visual editor (docs/ui-editor.md)" OFF)
option(ENABLE_FRONTEND_API "Use obs-frontend-api for UI functionality" OFF)
option(ENABLE_QT "Use Qt functionality" OFF)

# The editor needs Qt6 and the frontend API (main window as parent)
if(ENABLE_EDITOR)
  set(ENABLE_QT ON)
  set(ENABLE_FRONTEND_API ON)
endif()

include(compilerconfig)
include(defaults)
include(helpers)

add_library(${CMAKE_PROJECT_NAME} MODULE)

find_package(libobs REQUIRED)
target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::libobs)

# Signalsmith Stretch for the Creative pitch mode (header-only, vendored; SYSTEM keeps its warnings out of -Werror)
target_include_directories(
  ${CMAKE_PROJECT_NAME}
  SYSTEM
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/third-party/signalsmith-stretch/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/third-party/signalsmith-linear/include"
)

if(ENABLE_FRONTEND_API)
  find_package(obs-frontend-api REQUIRED)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE OBS::obs-frontend-api)
endif()

if(ENABLE_QT)
  find_package(Qt6 COMPONENTS Widgets Core)
  target_link_libraries(${CMAKE_PROJECT_NAME} PRIVATE Qt6::Core Qt6::Widgets)
  target_compile_options(
    ${CMAKE_PROJECT_NAME}
    PRIVATE $<$<C_COMPILER_ID:Clang,AppleClang>:-Wno-quoted-include-in-framework-header -Wno-comma>
  )
  set_target_properties(
    ${CMAKE_PROJECT_NAME}
    PROPERTIES AUTOMOC ON AUTOUIC ON AUTORCC ON
  )
  if(APPLE)
    # moc asks the compiler for its predefined macros; on the macOS runners that call fails with
    # "conflicting deployment targets"
    set_target_properties(${CMAKE_PROJECT_NAME} PROPERTIES AUTOMOC_COMPILER_PREDEFINES OFF)
  endif()
endif()

target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    src/plugin-main.cpp
    src/natural-pitch-filter.cpp
    src/filter-settings.cpp
    src/filter-settings.hpp
    src/audio/biquad.hpp
    src/audio/dynamics.cpp
    src/audio/dynamics.hpp
    src/audio/pitch-detector-yin.cpp
    src/audio/pitch-detector-yin.hpp
    src/audio/presets.hpp
    src/audio/psola-shifter.cpp
    src/audio/psola-shifter.hpp
    src/audio/voicing-detector.cpp
    src/audio/voicing-detector.hpp
    src/audio/saturator.cpp
    src/audio/saturator.hpp
    src/audio/smoothed-param.hpp
    src/audio/stretch-shifter.cpp
    src/audio/stretch-shifter.hpp
    src/audio/voice-engine.cpp
    src/audio/voice-engine.hpp
    src/ui/editor/telemetry-buffer.hpp
)

if(ENABLE_EDITOR)
  target_compile_definitions(${CMAKE_PROJECT_NAME} PRIVATE SNP_ENABLE_EDITOR)
  target_sources(
    ${CMAKE_PROJECT_NAME}
    PRIVATE
      src/ui/editor/editor.hpp
      src/ui/editor/editor-dialog.cpp
      src/ui/editor/editor-dialog.hpp
      src/ui/editor/formant-analyzer.cpp
      src/ui/editor/formant-analyzer.hpp
      src/ui/editor/level-meter.cpp
      src/ui/editor/level-meter.hpp
      src/ui/editor/response-graph.cpp
      src/ui/editor/response-graph.hpp
      src/ui/editor/editor.qrc
  )
endif()

# Spec: C++20 (the template defaults to C++17)
set_target_properties(${CMAKE_PROJECT_NAME} PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON)

set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})

configure_file(cmake/manifest.json.in manifest.json @ONLY)
target_add_resource(${CMAKE_PROJECT_NAME} "${CMAKE_CURRENT_BINARY_DIR}/manifest.json")
