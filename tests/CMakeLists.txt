# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
#
# Host unit tests. Deliberately dependency-free for now: adding a test framework
# is a decision to make when there is something worth asserting, not before.

add_executable(aotps3_test_version version_test.cpp)

target_link_libraries(aotps3_test_version PRIVATE aotps3_core)

aotps3_set_warnings(aotps3_test_version)

add_test(NAME version.identity COMMAND aotps3_test_version)
