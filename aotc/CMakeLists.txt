# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
#
# Host-side compiler. Never built for Android.

add_executable(aotc main.cpp)

target_link_libraries(aotc PRIVATE aotps3_core)

aotps3_set_warnings(aotc)
