# Copyright (c) 2026 Jokubas M.
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.16)

if(NOT CMAKE_TOOLCHAIN_FILE)
	set(CMAKE_TOOLCHAIN_FILE ${CMAKE_CURRENT_SOURCE_DIR}/cmake/arm-none-eabi.cmake)
endif()

project(HAPBoot C ASM)

execute_process(COMMAND git describe --always --dirty --abbrev=7 --exclude=*
		WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
		OUTPUT_VARIABLE GIT_REV OUTPUT_STRIP_TRAILING_WHITESPACE)

set(FAMILY "ARMCM3_STM32F1")
set(EXE_NAME hapboot_stm32f10x)

#------------------------------------------------------------------------------#
# 				   Patching
#------------------------------------------------------------------------------#

set(OPENBLT_DIR ${CMAKE_BINARY_DIR}/openblt-patched)
file(GLOB PATCHES ${CMAKE_SOURCE_DIR}/patches/*.patch)
list(SORT PATCHES)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${PATCHES})

file(REMOVE_RECURSE ${OPENBLT_DIR})
file(MAKE_DIRECTORY ${OPENBLT_DIR}/openblt)
execute_process(COMMAND git -C ${CMAKE_SOURCE_DIR}/openblt archive
			--output=${CMAKE_BINARY_DIR}/openblt.tar HEAD Target/Source
		RESULT_VARIABLE RESULT ERROR_VARIABLE OUTPUT)
if(NOT RESULT EQUAL 0)
	message(FATAL_ERROR "cannot read openblt (git submodule update --init?):\n${OUTPUT}")
endif()
file(ARCHIVE_EXTRACT INPUT ${CMAKE_BINARY_DIR}/openblt.tar DESTINATION ${OPENBLT_DIR}/openblt)

foreach(PATCH ${PATCHES})
	execute_process(COMMAND patch -p1 --forward --ignore-whitespace --binary -i ${PATCH}
			WORKING_DIRECTORY ${OPENBLT_DIR}
			RESULT_VARIABLE RESULT OUTPUT_VARIABLE OUTPUT ERROR_VARIABLE OUTPUT)
	if(NOT RESULT EQUAL 0)
		message(FATAL_ERROR "${PATCH} does not apply:\n${OUTPUT}")
	endif()
endforeach()

#------------------------------------------------------------------------------#
# 				  libopencm3
#------------------------------------------------------------------------------#

execute_process(COMMAND git -C ${CMAKE_SOURCE_DIR}/libopencm3 rev-parse HEAD
		OUTPUT_VARIABLE LIBOPENCM3_REV OUTPUT_STRIP_TRAILING_WHITESPACE
		RESULT_VARIABLE RESULT)
if(NOT RESULT EQUAL 0)
	message(FATAL_ERROR "cannot read libopencm3 (git submodule update --init?)")
endif()
# copy again after a submodule update
if(EXISTS ${CMAKE_SOURCE_DIR}/.git/modules/libopencm3/HEAD)
	set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
		${CMAKE_SOURCE_DIR}/.git/modules/libopencm3/HEAD)
endif()

set(LIBOPENCM3_DIR ${CMAKE_BINARY_DIR}/libopencm3)
set(LIBOPENCM3_STAMP ${LIBOPENCM3_DIR}/.copied-${LIBOPENCM3_REV})
set(LIBOPENCM3_LIB ${LIBOPENCM3_DIR}/lib/libopencm3_stm32f1.a)

add_custom_command(OUTPUT ${LIBOPENCM3_STAMP}
	COMMAND ${CMAKE_COMMAND} -E rm -rf ${LIBOPENCM3_DIR}
	COMMAND ${CMAKE_COMMAND} -E make_directory ${LIBOPENCM3_DIR}
	COMMAND git -C ${CMAKE_SOURCE_DIR}/libopencm3 archive
		--output=${CMAKE_BINARY_DIR}/libopencm3.tar HEAD
	COMMAND ${CMAKE_COMMAND} -E chdir ${LIBOPENCM3_DIR}
		${CMAKE_COMMAND} -E tar xf ${CMAKE_BINARY_DIR}/libopencm3.tar
	COMMAND ${CMAKE_COMMAND} -E touch ${LIBOPENCM3_STAMP}
	COMMENT "Copying libopencm3 ${LIBOPENCM3_REV}")

add_custom_target(libopencm3
	COMMAND make -C ${LIBOPENCM3_DIR} TARGETS=stm32/f1 PREFIX=${TOOLCHAIN_PREFIX}
	DEPENDS ${LIBOPENCM3_STAMP}
	BYPRODUCTS ${LIBOPENCM3_LIB}
	USES_TERMINAL)

set_property(DIRECTORY APPEND PROPERTY ADDITIONAL_CLEAN_FILES
	${LIBOPENCM3_DIR} ${CMAKE_BINARY_DIR}/libopencm3.tar)

#------------------------------------------------------------------------------#
# 				  Bootloader
#------------------------------------------------------------------------------#

set(OPENBLT_SRC ${OPENBLT_DIR}/openblt/Target/Source)
file(GLOB SOURCES
	${CMAKE_SOURCE_DIR}/src/*.c
	${CMAKE_SOURCE_DIR}/src/*.S
	${OPENBLT_SRC}/*.c
	${OPENBLT_SRC}/${FAMILY}/*.c
	${OPENBLT_SRC}/${FAMILY}/GCC/*.c)
# flash_layout.c is #included by the F1 flash driver
list(REMOVE_ITEM SOURCES ${CMAKE_SOURCE_DIR}/src/flash_layout.c)

set(LINKER_SCRIPT ${CMAKE_SOURCE_DIR}/src/stm32f103rb_flash.ld)

add_executable(${EXE_NAME}.elf ${SOURCES})
add_dependencies(${EXE_NAME}.elf libopencm3)

target_include_directories(${EXE_NAME}.elf PRIVATE
	${CMAKE_SOURCE_DIR}/src
	${OPENBLT_SRC}
	${OPENBLT_SRC}/${FAMILY}
	${OPENBLT_SRC}/${FAMILY}/GCC
	${LIBOPENCM3_DIR}/include)

target_compile_definitions(${EXE_NAME}.elf PRIVATE
	STM32F1
	__STACK_SIZE=0x0800
	GIT_REV="${GIT_REV}")

target_compile_options(${EXE_NAME}.elf PRIVATE
	-mcpu=cortex-m3 -mthumb
	-Os -g -flto
	-fno-builtin-printf
	-fno-strict-aliasing
	-ffunction-sections -fdata-sections
	-Wall)

target_link_options(${EXE_NAME}.elf PRIVATE
	-mcpu=cortex-m3 -mthumb
	-Os -flto -fno-builtin-printf
	-nostartfiles
	-specs=nano.specs
	-T${LINKER_SCRIPT}
	-Wl,--gc-sections
	-Wl,-Map=${EXE_NAME}.map
	-Wl,--print-memory-usage)

set_property(TARGET ${EXE_NAME}.elf APPEND PROPERTY LINK_DEPENDS ${LINKER_SCRIPT})
target_link_libraries(${EXE_NAME}.elf ${LIBOPENCM3_LIB})

add_custom_command(TARGET ${EXE_NAME}.elf POST_BUILD
	COMMAND ${CMAKE_OBJCOPY} -Obinary ${EXE_NAME}.elf ${EXE_NAME}.bin
	COMMAND ${CMAKE_OBJCOPY} -Oihex ${EXE_NAME}.elf ${EXE_NAME}.hex
	COMMAND ${CMAKE_SIZE} -B -d ${EXE_NAME}.elf
	COMMENT "Generating bootloader image...")
