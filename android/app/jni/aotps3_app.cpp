// SPDX-License-Identifier: GPL-2.0-only
// SPDX-FileCopyrightText: 2027 AOT-PS3 contributors
//
// JNI facade for the shell app. The app owns no engine logic: it opens the
// document the user picked, hands the descriptor over, and displays the answer.

#include <jni.h>

#include <cstdint>
#include <cstdio>
#include <string>

#include "aotps3/disc.h"
#include "aotps3/version.h"

namespace {

std::string human_bytes(std::uint64_t bytes) {
    static const char* const units[] = {"B", "KB", "MB", "GB", "TB"};
    double value = static_cast<double>(bytes);
    std::size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < sizeof units / sizeof units[0]) {
        value /= 1024.0;
        ++unit;
    }
    char text[64];
    std::snprintf(text, sizeof text, unit == 0 ? "%.0f %s" : "%.1f %s", value, units[unit]);
    return text;
}

std::string describe(const aotps3::disc::Info& info) {
    std::string text;
    text += "PS3 disc found\n\n";
    text += "ID:      " + info.title_id + "\n";
    text += "Title:   " + (info.title.empty() ? std::string("(no title)") : info.title) + "\n";
    if (!info.app_version.empty()) {
        text += "Version: " + info.app_version + "\n";
    }
    text += "Image:   " + human_bytes(info.image_bytes) + "\n";
    text += std::string("PS3_DISC.SFB: ") + (info.has_disc_sfb ? "present" : "missing") + "\n";
    text += "\n";
    text += "This build cannot play the game.\n";
    text += "No AOT pack exists for this title, and the compiler that\n";
    text += "makes packs is not finished. Nothing was executed from\n";
    text += "this image. The ID above is what a future build needs.\n";
    return text;
}

} // namespace

extern "C" JNIEXPORT jstring JNICALL
Java_dev_aotps3_MainActivity_nativeVersion(JNIEnv* env, jobject /*thiz*/) {
    return env->NewStringUTF(aotps3::build_id());
}

extern "C" JNIEXPORT jstring JNICALL
Java_dev_aotps3_MainActivity_nativeProbeIso(JNIEnv* env, jobject /*thiz*/, jint fd) {
    aotps3::disc::Info info;
    std::string error;
    const aotps3::disc::Status status =
        aotps3::disc::probe_iso_fd(static_cast<int>(fd), &info, &error);

    std::string text;
    if (status == aotps3::disc::Status::ok) {
        text = describe(info);
    } else {
        text = "Cannot use this image.\n\n";
        text += aotps3::disc::status_string(status);
        if (!error.empty()) {
            text += "\n(" + error + ")";
        }
        text += "\n\nPick a decrypted PS3 disc image (.iso) that you own.";
    }
    return env->NewStringUTF(text.c_str());
}
