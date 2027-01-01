cmake_minimum_required(VERSION 3.24)
project(desmic VERSION 0.1.0 LANGUAGES C CXX)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(DESMIC_NATIVE "Optimize for this machine's CPU" OFF)
set(DESMIC_ISA "" CACHE STRING "Or for any CPU of this level: x86-64-v2, x86-64-v3 or x86-64-v4")
option(DESMIC_STANDALONE "Make one file that works without installing anything else" ${WIN32})

find_package(Threads REQUIRED)
include(FetchContent)
if(DESMIC_STANDALONE)
  FetchContent_Declare(SDL3
    URL https://github.com/libsdl-org/SDL/releases/download/release-3.4.22/SDL3-3.4.22.tar.gz
    URL_HASH SHA256=60311d7eb782ba4db8dcf29c01c25e04071973a464a31dd96016dcdbe3ec9427
    EXCLUDE_FROM_ALL SYSTEM)
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  foreach(unused AUDIO CAMERA GPU HAPTIC JOYSTICK RENDER SENSOR)
    set(SDL_${unused} OFF CACHE BOOL "" FORCE)
  endforeach()
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_compile_options("SHELL:-include ${CMAKE_SOURCE_DIR}/cmake/older_glibc.h")
  endif()
  FetchContent_MakeAvailable(SDL3)
  if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  else()
    add_link_options(-static-libgcc -static-libstdc++)
    if(WIN32)
      add_link_options(-static)
    endif()
  endif()
else()
  find_package(SDL3 3.2 REQUIRED)
endif()

FetchContent_Declare(imgui
  URL https://github.com/ocornut/imgui/archive/refs/tags/v1.93.1.tar.gz)
FetchContent_MakeAvailable(imgui)

# Math core: no GUI dependencies.
add_library(desmic_core STATIC src/program.cpp src/statistics.cpp src/parser.cpp src/catalog.cpp src/compiler.cpp src/objects.cpp src/geometry.cpp src/complex.cpp src/integrals.cpp src/writer.cpp src/regression.cpp src/formula.cpp src/formula_edit.cpp src/expression.cpp src/document.cpp src/history.cpp src/memory_pools.cpp src/parallel.cpp src/ranges.cpp src/plot.cpp src/surface.cpp src/camera.cpp src/trace.cpp src/packed.cpp src/curve_parts.cpp src/plot_cache.cpp src/intersections.cpp src/plotter.cpp)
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

add_executable(desmic WIN32 src/main.cpp src/panel.cpp src/table.cpp src/formula_input.cpp src/function_menu.cpp src/settings.cpp src/graph.cpp src/files.cpp src/space.cpp src/gl.cpp src/curve_renderer.cpp src/scene_renderer.cpp ${FONT_HEADER})
target_include_directories(desmic PRIVATE ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(desmic PRIVATE desmic_core imgui)

enable_testing()
add_executable(desmic_tests tests/tests.cpp)
target_link_libraries(desmic_tests PRIVATE desmic_core)
add_test(NAME core COMMAND desmic_tests)

foreach(t desmic_core desmic desmic_tests)
  if(MSVC)
    target_compile_options(${t} PRIVATE /W4 /utf-8)
    if(DESMIC_ISA STREQUAL "x86-64-v3")
      target_compile_options(${t} PRIVATE /arch:AVX2)
    elseif(DESMIC_ISA STREQUAL "x86-64-v4")
      target_compile_options(${t} PRIVATE /arch:AVX512)
    endif()
  else()
    target_compile_options(${t} PRIVATE -Wall -Wextra $<$<CONFIG:Release>:-O3>)
    if(DESMIC_NATIVE)
      target_compile_options(${t} PRIVATE -march=native)
    elseif(DESMIC_ISA)
      target_compile_options(${t} PRIVATE -march=${DESMIC_ISA})
    endif()
  endif()
endforeach()
