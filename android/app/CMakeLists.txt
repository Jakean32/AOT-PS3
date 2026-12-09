# SPDX-License-Identifier: GPL-2.0-only
# SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
#
# Native part of the Android app shell. It links the engine library and adds
# only the JNI facade, so no engine logic can drift into the UI layer.

add_library(aotps3_app SHARED jni/aotps3_app.cpp)

target_link_libraries(aotps3_app PRIVATE aotps3_core log)

aotps3_set_warnings(aotps3_app)
