# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
#
# Android toolchain for AOT-PS3.
#
# This file is a thin, opinionated wrapper around the NDK's own
# android.toolchain.cmake. It exists so that the invariants below are set in one
# place instead of being repeated (and eventually drifting) in presets:
#
#   * one ABI:            arm64-v8a
#   * one API floor:      android-29 (Android 10)
#   * 16 KB page aligned: every .so, because Android 15+ devices use 16 KB
#                         kernels and Google Play requires it for API 35+
#   * armv8-a baseline:   a v8.2 binary would refuse to start on the many
#                         Cortex-A53/A55 devices that still exist. Hot code may
#                         be built for v8.2 per device/title via
#                         -DAOTPS3_ARM_ARCH=armv8.2-a and runtime dispatch.
#
# Usage: cmake --preset android-arm64-release
#   (or -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-android.cmake)

if(NOT DEFINED CMAKE_TOOLCHAIN_FILE OR NOT CMAKE_TOOLCHAIN_FILE MATCHES "toolchain-android\\.cmake$")
    message(FATAL_ERROR
        "cmake/toolchain-android.cmake must be selected with CMAKE_TOOLCHAIN_FILE. "
        "Use the android-arm64-* presets in CMakePresets.json.")
endif()

# --- Locate the NDK ---------------------------------------------------------

set(_aotps3_ndk_candidates
    "${AOTPS3_NDK}"
    "$ENV{ANDROID_NDK_HOME}"
    "$ENV{ANDROID_NDK_ROOT}"
    "$ENV{ANDROID_NDK}")

# Fall back to the newest NDK installed in the usual SDK locations.
foreach(_root
        "$ENV{ANDROID_SDK_ROOT}/ndk"
        "$ENV{ANDROID_HOME}/ndk"
        "$ENV{HOME}/Android/Sdk/ndk"
        "/usr/local/lib/android/sdk/ndk"
        "/opt/android-sdk/ndk")
    if(IS_DIRECTORY "${_root}")
        file(GLOB _ndks RELATIVE "${_root}" LIST_DIRECTORIES true "${_root}/[0-9]*")
        if(_ndks)
            list(SORT _ndks COMPARE NATURAL ORDER DESCENDING)
            list(GET _ndks 0 _newest)
            list(APPEND _aotps3_ndk_candidates "${_root}/${_newest}")
        endif()
    endif()
endforeach()

set(AOTPS3_NDK "")
foreach(_candidate IN LISTS _aotps3_ndk_candidates)
    if(_candidate AND EXISTS "${_candidate}/build/cmake/android.toolchain.cmake")
        set(AOTPS3_NDK "${_candidate}")
        break()
    endif()
endforeach()

if(NOT AOTPS3_NDK)
    message(FATAL_ERROR
        "Android NDK not found.\n"
        "Install NDK r28 or newer (Android Studio: SDK Manager -> NDK (Side by side);\n"
        "or download the zip from developer.android.com/ndk/downloads) and then either\n"
        "  export ANDROID_NDK_HOME=/path/to/ndk/28.x\n"
        "or pass -DAOTPS3_NDK=/path/to/ndk/28.x")
endif()

# Record which NDK produced an artifact: the pack manifest carries this id, and a
# pack built by a different toolchain must refuse to load rather than crash.
execute_process(
    COMMAND cat "${AOTPS3_NDK}/source.properties"
    OUTPUT_VARIABLE _aotps3_ndk_props
    ERROR_QUIET)
string(REGEX MATCH "Pkg\\.Revision = ([0-9.]+)" _ "${_aotps3_ndk_props}")
set(AOTPS3_NDK_REVISION "${CMAKE_MATCH_1}")
if(NOT AOTPS3_NDK_REVISION)
    set(AOTPS3_NDK_REVISION "unknown")
endif()
message(STATUS "AOT-PS3: NDK ${AOTPS3_NDK_REVISION} at ${AOTPS3_NDK}")

# --- Guest baseline ---------------------------------------------------------

set(AOTPS3_ARM_ARCH "armv8-a" CACHE STRING
    "ARM architecture baseline for engine code (armv8-a is the safe default; armv8.2-a for known devices)")
set_property(CACHE AOTPS3_ARM_ARCH PROPERTY STRINGS armv8-a armv8.1-a armv8.2-a)

# --- Hand over to the NDK toolchain ----------------------------------------

set(ANDROID_ABI            arm64-v8a          CACHE STRING "" FORCE)
set(ANDROID_PLATFORM       android-29         CACHE STRING "" FORCE)
set(ANDROID_NDK            "${AOTPS3_NDK}"    CACHE PATH   "" FORCE)
# Static libc++ keeps the engine to a single .so and avoids a second STL copy in
# the APK; the app layer is Kotlin and talks over JNI.
set(ANDROID_STL            c++_static         CACHE STRING "" FORCE)

set(_aotps3_16k "-Wl,-z,max-page-size=16384 -Wl,-z,common-page-size=16384")
set(CMAKE_EXE_LINKER_FLAGS_INIT    "${_aotps3_16k}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_aotps3_16k}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_aotps3_16k}")

set(CMAKE_C_FLAGS_INIT   "-march=${AOTPS3_ARM_ARCH} -fstack-protector-strong -D_FORTIFY_SOURCE=2")
set(CMAKE_CXX_FLAGS_INIT "-march=${AOTPS3_ARM_ARCH} -fstack-protector-strong -D_FORTIFY_SOURCE=2")
# Guest FP semantics are not host FP semantics: no contraction, no fast-math.
set(CMAKE_CXX_FLAGS_INIT "${CMAKE_CXX_FLAGS_INIT} -ffp-contract=off")

include("${AOTPS3_NDK}/build/cmake/android.toolchain.cmake")
