# Copyright (c) 2026 Jokubas M.
# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)

# the boards and bindings live in this repo
list(APPEND BOARD_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
list(APPEND DTS_ROOT ${CMAKE_CURRENT_SOURCE_DIR})
# CMake 4 finds no SDK without a toolchain variant
if(NOT DEFINED ZEPHYR_TOOLCHAIN_VARIANT AND NOT DEFINED ENV{ZEPHYR_TOOLCHAIN_VARIANT})
    set(ZEPHYR_TOOLCHAIN_VARIANT zephyr)
endif()

# CMake 4.5 warns about the RP2040 boot2 sub-build, which installs nothing
set(CMAKE_POLICY_DEFAULT_CMP0225 NEW)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(hapboot)

# EXTRAVERSION in VERSION is the release month, YYYY.MM
if(NOT APP_VERSION_EXTRA MATCHES "^([0-9]+)\\.([0-9]+)$")
    message(FATAL_ERROR "EXTRAVERSION in VERSION must be YYYY.MM")
endif()
math(EXPR RELEASE_YYMM "${CMAKE_MATCH_1} % 100 * 100 + ${CMAKE_MATCH_2}")

find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-parse --short=7 HEAD
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        OUTPUT_VARIABLE GIT_SHA1
        ERROR_QUIET
        OUTPUT_STRIP_TRAILING_WHITESPACE
    )
endif()
if(NOT GIT_SHA1)
    set(GIT_SHA1 "0000000")
endif()

file(GLOB app_sources CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/src/*.c)
if(NOT CONFIG_HAPBOOT_CAN_LEDS)
    list(REMOVE_ITEM app_sources ${CMAKE_CURRENT_SOURCE_DIR}/src/can_leds.c)
endif()
if(NOT CONFIG_CAN_MCP251XFD)
    list(REMOVE_ITEM app_sources ${CMAKE_CURRENT_SOURCE_DIR}/src/can_mcp251xfd.c)
endif()
target_sources(app PRIVATE ${app_sources})

zephyr_linker_sources(ROM_START SORT_KEY 0x3info src/info_rom.ld)

target_include_directories(app PRIVATE src)

zephyr_compile_definitions(
    APP_HASH_VERSION="${GIT_SHA1}"
    RELEASE_YYMM=${RELEASE_YYMM}
)
