# ColdChromeBox360 - console build through xsdk's CMake toolchain file. The top-level Makefile
# drives this; see README.md "Building". Produces build/xbox/coldchromebox360.xex, whose log xsdk
# writes beside it as game:\coldchromebox360.log.
cmake_minimum_required(VERSION 3.25)
project(coldchromebox360 C)

if(NOT XSDK)
	message(FATAL_ERROR "Configure with -DCMAKE_TOOLCHAIN_FILE=<xsdk>/cmake/xsdk.cmake (or run `make`).")
endif()

file(GLOB_RECURSE CC_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/src/*.c")

add_executable(coldchromebox360 ${CC_SOURCES})
set_target_properties(coldchromebox360 PROPERTIES C_STANDARD 17 C_EXTENSIONS ON)
target_include_directories(coldchromebox360 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_options(coldchromebox360 PRIVATE -Wall -Wextra -Werror -O2)
# Writes coldchromebox360_shaders.h with ui_vert and ui_frag.
xsdk_add_shaders(coldchromebox360 src/ui/shaders/ui.vert src/ui/shaders/ui.frag)
xsdk_add_xex(coldchromebox360 TITLE_ID 0x43435842 NAME "ColdChromeBox360" VERSION 0.1.0.0)
