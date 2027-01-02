cmake_minimum_required(VERSION 3.16)
if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/../../toolchain-app.cmake")
endif()
project(tanmatsuexpert_module C)
option(BARISTA_TESTKIT "Enable debugcon testkit" OFF)
option(BARISTA_DUAL_CORE "Enable dual-core worker" ON)

set(APP_SOURCES
    tanmatsuexpert_core.c
    module_entry.c
)

set(APP_INCLUDES
    ../../main
    ../../main/text
    ../../main/text/internal
    .
    ../../include
    ../../include/esp_additions/include
)

add_library(module_obj OBJECT ${APP_SOURCES})
target_include_directories(module_obj PRIVATE ${APP_INCLUDES})
target_compile_options(module_obj PRIVATE
    -Wall -Wextra -Wno-unused-parameter
    -Os -fPIC
    -ffunction-sections -fdata-sections -fno-common
    -D__thread=
    -DESP_PLATFORM
)
if(BARISTA_TESTKIT)
    target_compile_options(module_obj PRIVATE -DBARISTA_TESTKIT)
endif()
if(BARISTA_DUAL_CORE)
    target_compile_options(module_obj PRIVATE -DBARISTA_DUAL_CORE=1)
else()
    target_compile_options(module_obj PRIVATE -DBARISTA_DUAL_CORE=0)
endif()
target_compile_options(module_obj PRIVATE
    "SHELL:-include freertos/FreeRTOS.h"
    "SHELL:-include freertos/semphr.h"
    "SHELL:-include freertos/task.h"
    "SHELL:-include freertos/queue.h"
    "SHELL:-include freertos/event_groups.h"
)

set(LINK_SCRIPT ${CMAKE_BINARY_DIR}/link_module.sh)
file(GENERATE OUTPUT ${LINK_SCRIPT} CONTENT
"#!/bin/sh
${CMAKE_C_COMPILER} \\
    -march=rv32imafc_zicsr_zifencei_zaamo_zalrsc_xesploop_xespv2p1 -mabi=ilp32f \\
    -shared -nostdlib \\
    -Wl,--gc-sections \\
    -Wl,-Bsymbolic \\
    -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/../../app_version.script \\
    -Wl,-T,${CMAKE_CURRENT_SOURCE_DIR}/../../app.ld \\
    -Wl,-Map=${CMAKE_BINARY_DIR}/tanmatsuexpert.map \\
    -L${CMAKE_CURRENT_SOURCE_DIR}/../../fakelib \\
    $<JOIN:$<TARGET_OBJECTS:module_obj>, > \\
    -lapp -lall \\
    -o ${CMAKE_BINARY_DIR}/tanmatsuexpert.so
")

add_custom_command(OUTPUT ${CMAKE_BINARY_DIR}/tanmatsuexpert.so
    COMMAND sh ${LINK_SCRIPT}
    DEPENDS module_obj
        $<TARGET_OBJECTS:module_obj>
        ${CMAKE_CURRENT_SOURCE_DIR}/../../app.ld
        ${CMAKE_CURRENT_SOURCE_DIR}/../../app_version.script
        ${CMAKE_CURRENT_SOURCE_DIR}/../../fakelib/liball.so
        ${CMAKE_CURRENT_SOURCE_DIR}/../../fakelib/libapp.so
    COMMENT "Linking tanmatsuexpert.so"
)
add_custom_target(tanmatsuexpert ALL DEPENDS ${CMAKE_BINARY_DIR}/tanmatsuexpert.so)
