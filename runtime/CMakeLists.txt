# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
#
# The guest runtime. This is the library that ships inside the APK and is linked
# by AOT-compiled game code. It is built for Android arm64 and, for tests, for
# the host.

# One interface library so every consumer (engine, tests, later hle/ rsx/) sees
# the same include path and flags.
add_library(aotps3_engine INTERFACE)
target_include_directories(aotps3_engine INTERFACE "${PROJECT_SOURCE_DIR}/include")

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    target_compile_options(aotps3_engine INTERFACE
        -fno-exceptions  # no exception may cross the guest ABI boundary
        -fno-rtti)
endif()

# aotps3_core: build identity + (from P0.5) the guest memory subsystem.
add_library(aotps3_core STATIC
    core/version.cpp)

target_link_libraries(aotps3_core PUBLIC aotps3_engine)
target_compile_definitions(aotps3_core PRIVATE
    $<$<BOOL:${ANDROID}>:AOTPS3_NDK_REVISION="${AOTPS3_NDK_REVISION}">)

aotps3_set_warnings(aotps3_core)
