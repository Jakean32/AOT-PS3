// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// JNI facade. The app owns no engine logic: it opens the document the user
// picked, hands the descriptor over with a writable directory and the path of
// the user's keys file, and displays the answer that comes back.

#include <jni.h>

#include <cstdint>
#include <cstdio>
#include <string>

#include "aotps3/ondevice.h"
#include "aotps3/version.h"

namespace {

std::string text_from(JNIEnv* env, jstring value) {
    if (value == nullptr) {
        return std::string();
    }
    const char* utf = env->GetStringUTFChars(value, nullptr);
    if (utf == nullptr) {
        return std::string();
    }
    std::string text(utf);
    env->ReleaseStringUTFChars(value, utf);
    return text;
}

} // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_dev_aotps3_MainActivity_nativeVersion(JNIEnv* env, jobject /*thiz*/) {
    return env->NewStringUTF(aotps3::build_id());
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_aotps3_MainActivity_nativeBuildPack(JNIEnv* env, jobject /*thiz*/, jint fd,
                                            jstring out_dir, jstring keys_path) {
    const aotps3::ondevice::Result result = aotps3::ondevice::build_from_iso_fd(
        static_cast<int>(fd), text_from(env, out_dir), text_from(env, keys_path));
    return env->NewStringUTF(result.text.c_str());
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_aotps3_MainActivity_nativeBuildPackFromElf(JNIEnv* env, jobject /*thiz*/, jint fd,
                                                    jstring out_dir, jstring keys_path) {
    const aotps3::ondevice::Result result = aotps3::ondevice::build_from_elf_fd(
        static_cast<int>(fd), text_from(env, out_dir), text_from(env, keys_path));
    return env->NewStringUTF(result.text.c_str());
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_aotps3_MainActivity_nativeInspectFirmware(JNIEnv* env, jobject /*thiz*/, jint fd) {
    const aotps3::ondevice::Result result =
        aotps3::ondevice::inspect_firmware_fd(static_cast<int>(fd));
    return env->NewStringUTF(result.text.c_str());
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_aotps3_MainActivity_nativeInstallFirmware(JNIEnv* env, jobject /*thiz*/, jint fd,
                                                   jstring out_dir, jstring keys_path) {
    const aotps3::ondevice::Result result = aotps3::ondevice::install_firmware_fd(
        static_cast<int>(fd), text_from(env, out_dir), text_from(env, keys_path));
    return env->NewStringUTF(result.text.c_str());
}
