# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
#
# Host unit tests. Deliberately dependency-free: adding a test framework is a
# decision to make when there is something worth asserting, not before.

add_executable(aotps3_test_version version_test.cpp)
target_link_libraries(aotps3_test_version PRIVATE aotps3_core)
aotps3_set_warnings(aotps3_test_version)
add_test(NAME version.identity COMMAND aotps3_test_version)

add_executable(aotps3_test_mem mem_test.cpp)
target_link_libraries(aotps3_test_mem PRIVATE aotps3_core)
aotps3_set_warnings(aotps3_test_mem)
add_test(NAME mem.guest_memory COMMAND aotps3_test_mem)

add_executable(aotps3_test_pack pack_test.cpp)
target_link_libraries(aotps3_test_pack PRIVATE aotps3_core)
aotps3_set_warnings(aotps3_test_pack)
add_test(NAME pack.v1 COMMAND aotps3_test_pack)

add_executable(aotps3_test_disc disc_test.cpp)
target_link_libraries(aotps3_test_disc PRIVATE aotps3_core)
aotps3_set_warnings(aotps3_test_disc)
add_test(NAME disc.probe COMMAND aotps3_test_disc)

add_executable(aotps3_test_coverage coverage_test.cpp)
target_link_libraries(aotps3_test_coverage PRIVATE aotps3_core)
aotps3_set_warnings(aotps3_test_coverage)
add_test(NAME coverage.accounting COMMAND aotps3_test_coverage)

add_executable(aotps3_test_crypto crypto_test.cpp)
target_link_libraries(aotps3_test_crypto PRIVATE aotps3_core)
aotps3_set_warnings(aotps3_test_crypto)
add_test(NAME crypto.primitives COMMAND aotps3_test_crypto)

add_executable(aotps3_test_inflate inflate_test.cpp)
target_link_libraries(aotps3_test_inflate PRIVATE aotps3_core)
aotps3_set_warnings(aotps3_test_inflate)
add_test(NAME inflate.zlib COMMAND aotps3_test_inflate)

add_executable(aotps3_test_firmware firmware_test.cpp)
target_link_libraries(aotps3_test_firmware PRIVATE aotps3_core)
aotps3_set_warnings(aotps3_test_firmware)
add_test(NAME firmware.containers COMMAND aotps3_test_firmware)

add_executable(aotps3_test_elf elf_test.cpp)
target_link_libraries(aotps3_test_elf PRIVATE aotps3_core)
aotps3_set_warnings(aotps3_test_elf)
add_test(NAME elf.frontend COMMAND aotps3_test_elf)

add_executable(aotps3_test_ondevice ondevice_test.cpp)
target_link_libraries(aotps3_test_ondevice PRIVATE aotps3_core)
aotps3_set_warnings(aotps3_test_ondevice)
add_test(NAME ondevice.frontend COMMAND aotps3_test_ondevice)
