cmake_minimum_required(VERSION 3.24)
project(desmic VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(DESMIC_NATIVE "Optimize for this machine's CPU" OFF)

find_package(Threads REQUIRED)
find_package(SDL3 3.2 REQUIRED)

include(FetchContent)
FetchContent_Declare(imgui
  URL https://github.com/ocornut/imgui/archive/refs/tags/v1.93.1.tar.gz)
FetchContent_MakeAvailable(imgui)

# Math core: no GUI dependencies.
add_library(desmic_core STATIC src/program.cpp src/parser.cpp src/compiler.cpp src/integrals.cpp src/regression.cpp src/formula.cpp src/formula_edit.cpp src/expression.cpp src/document.cpp src/history.cpp src/plot.cpp src/packed.cpp src/plot_cache.cpp src/intersections.cpp src/plotter.cpp)
target_include_directories(desmic_core PUBLIC src)
target_link_libraries(desmic_core PUBLIC Threads::Threads)

add_library(imgui STATIC
  ${imgui_SOURCE_DIR}/imgui.cpp
  ${imgui_SOURCE_DIR}/imgui_draw.cpp
  ${imgui_SOURCE_DIR}/imgui_tables.cpp
  ${imgui_SOURCE_DIR}/imgui_widgets.cpp
  ${imgui_SOURCE_DIR}/misc/cpp/imgui_stdlib.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_sdl3.cpp
  ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp)
target_include_directories(imgui SYSTEM PUBLIC
  ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends ${imgui_SOURCE_DIR}/misc/cpp)
target_link_libraries(imgui PUBLIC SDL3::SDL3 ${CMAKE_DL_LIBS})

# Embed the UI font so the binary is self-contained.
add_executable(embed_font ${imgui_SOURCE_DIR}/misc/fonts/binary_to_compressed_c.cpp)
set(FONT_HEADER ${CMAKE_BINARY_DIR}/generated/roboto_font.h)
add_custom_command(OUTPUT ${FONT_HEADER}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/generated
  COMMAND embed_font ${imgui_SOURCE_DIR}/misc/fonts/Roboto-Medium.ttf roboto > ${FONT_HEADER}
  DEPENDS embed_font VERBATIM)

add_executable(desmic src/main.cpp src/panel.cpp src/table.cpp src/formula_input.cpp src/settings.cpp src/graph.cpp src/files.cpp src/curve_renderer.cpp ${FONT_HEADER})
target_include_directories(desmic PRIVATE ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(desmic PRIVATE desmic_core imgui)

enable_testing()
add_executable(desmic_tests tests/tests.cpp)
target_link_libraries(desmic_tests PRIVATE desmic_core)
add_test(NAME core COMMAND desmic_tests)

foreach(t desmic_core desmic desmic_tests)
  if(MSVC)
    target_compile_options(${t} PRIVATE /W4)
  else()
    target_compile_options(${t} PRIVATE -Wall -Wextra $<$<CONFIG:Release>:-O3>)
    if(DESMIC_NATIVE)
      target_compile_options(${t} PRIVATE -march=native)
    endif()
  endif()
endforeach()
