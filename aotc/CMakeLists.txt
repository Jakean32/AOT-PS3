# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
#
# Host-side compiler. Never built for Android.

# Pack container (plan P0.4). A separate target because the runtime needs the
# reader later and because the tests should link the packer without the CLI.
add_library(aotps3_pack STATIC pack/pack.cpp)

target_link_libraries(aotps3_pack PUBLIC aotps3_core)
target_include_directories(aotps3_pack PUBLIC "${PROJECT_SOURCE_DIR}/include")

aotps3_set_warnings(aotps3_pack)

add_executable(aotc main.cpp)

target_link_libraries(aotc PRIVATE aotps3_pack)

aotps3_set_warnings(aotc)
