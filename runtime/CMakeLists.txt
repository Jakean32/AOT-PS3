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

# Sources shared by the host tests and the shipped engine library.
set(AOTPS3_CORE_SOURCES
    core/version.cpp
    core/coverage.cpp
    core/inflate.cpp
    crypto/crypto.cpp
    disc/iso_probe.cpp
    elf/elf_image.cpp
    firmware/pup.cpp
    firmware/self.cpp
    mem/guest_memory.cpp
    ondevice/compile.cpp
    pack/pack.cpp
    ppu/ppu_disasm.cpp)

# On Android the engine is the one shipped .so; on the host it is a static
# library linked into the tools and tests. The 16 KB alignment check in CI runs
# on the Android artifact, which is why the Android build must produce a real
# shared object, even at this stage.
if(ANDROID)
    add_library(aotps3_core SHARED ${AOTPS3_CORE_SOURCES})
    set_target_properties(aotps3_core PROPERTIES OUTPUT_NAME aotps3)
else()
    add_library(aotps3_core STATIC ${AOTPS3_CORE_SOURCES})
endif()

target_link_libraries(aotps3_core PUBLIC aotps3_engine)
target_compile_definitions(aotps3_core PRIVATE
    $<$<BOOL:${ANDROID}>:AOTPS3_NDK_REVISION="${AOTPS3_NDK_REVISION}">)

aotps3_set_warnings(aotps3_core)
