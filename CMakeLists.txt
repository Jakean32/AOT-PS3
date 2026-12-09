# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
#
# AOT-PS3 top-level build.
#
# Two kinds of target live here:
#   * host tools  (aotc: loader, lifters, emitter, packer)  -> never built for Android
#   * engine      (runtime/, later hle/ rsx/ fallback/)     -> built for Android arm64
#
# Presets in CMakePresets.json are the supported entry points; do not invent
# build directories or flag sets by hand, because the Android ones encode
# invariants (single ABI, API floor, 16 KB page alignment) that CI checks.

cmake_minimum_required(VERSION 3.27)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

project(aotps3
    VERSION 0.2.0
    DESCRIPTION "Ahead-of-time recompiler for PlayStation 3 titles (Android first)"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(AOTPS3_BUILD_TESTS "Build the unit test suite" ON)
option(AOTPS3_WERROR "Treat compiler warnings as errors (CI enables this)" OFF)

# --- Platform invariants -----------------------------------------------------
# These are enforced, not documented-and-hoped: a build that violates them is a
# build that produces an artifact the app or Google Play will reject.

if(ANDROID)
    if(NOT ANDROID_ABI STREQUAL "arm64-v8a")
        message(FATAL_ERROR
            "AOT-PS3 ships arm64-v8a only, but ANDROID_ABI='${ANDROID_ABI}'.\n"
            "Use the android-arm64-* presets; a fat APK is not a supported artifact.")
    endif()

    if(ANDROID_PLATFORM MATCHES "^android-([0-9]+)$")
        if(CMAKE_MATCH_1 LESS 29)
            message(FATAL_ERROR
                "AOT-PS3 requires API 29 (Android 10) or newer, got '${ANDROID_PLATFORM}'.")
        endif()
    endif()

    if(NOT AOTPS3_16K_LINK_FLAGS)
        message(FATAL_ERROR
            "Android builds must be 16 KB page aligned (see cmake/toolchain-android.cmake).")
    endif()

    # Applied to every executable and shared object in this tree. The NDK
    # overrides the *_LINKER_FLAGS_INIT variables, so this is the reliable path.
    add_link_options(${AOTPS3_16K_LINK_FLAGS})
endif()

# --- Warnings ---------------------------------------------------------------
# A single helper so every target is held to the same standard. `-Werror` is a
# CI switch (AOTPS3_WERROR=ON), not a local default: warning fatigue is how real
# warnings get ignored.

function(aotps3_set_warnings target)
    target_compile_options(${target} PRIVATE
        -Wall -Wextra -Wpedantic -Wshadow -Wnon-virtual-dtor
        -Wold-style-cast -Wcast-align -Wunused -Woverloaded-virtual
        -Wconversion -Wsign-conversion -Wdouble-promotion
        -Wformat=2 -Wimplicit-fallthrough)

    if(AOTPS3_WERROR)
        target_compile_options(${target} PRIVATE -Werror)
    endif()
endfunction()

# --- Targets ----------------------------------------------------------------

add_subdirectory(runtime)

# The app shell is Android-only: it is the JNI facade plus the packaging glue.
if(ANDROID)
    add_subdirectory(android/app)
endif()

# Host-only tooling. The compiler never runs on the device: it is built for the
# developer machine and emits ARM64 code with the NDK clang.
if(NOT ANDROID)
    add_subdirectory(aotc)
endif()

if(AOTPS3_BUILD_TESTS AND NOT ANDROID AND CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    enable_testing()
    add_subdirectory(tests)
endif()

message(STATUS "AOT-PS3 ${PROJECT_VERSION} | system=${CMAKE_SYSTEM_NAME} "
               "arch=${CMAKE_SYSTEM_PROCESSOR} build=${CMAKE_BUILD_TYPE} "
               "werror=${AOTPS3_WERROR}")
