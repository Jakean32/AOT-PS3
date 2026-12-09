# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
#
# Host-side compiler. Never built for Android.

# The compiler reads and writes packs with the engine library, because the
# on-device build driver needs the same writer (runtime/pack/pack.cpp). One
# copy, one behaviour: a pack the phone writes must read the same as a host one.
add_executable(aotc main.cpp)

target_link_libraries(aotc PRIVATE aotps3_core)

aotps3_set_warnings(aotc)
