// SPDX-License-Identifier: GPL-2.0-or-later
// JNI wrapper for on-device game preparation (link_modules).
// Standalone: only includes link_modules.h and JNI headers.

#include <jni.h>
#include <string>
#include <vector>
#include <android/log.h>
#include "link_modules.h"

#define LOG_TAG "SotC-Prep"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

extern "C" JNIEXPORT jint JNICALL
Java_io_github_ajncsystem_sotc_LauncherActivity_prepareGame(JNIEnv* env, jclass clazz,
                                                            jstring game_dir, jstring output_dir,
                                                            jobjectArray sys_modules, jobject error_sb) {
    const char* game_dir_c = env->GetStringUTFChars(game_dir, nullptr);
    const char* output_dir_c = env->GetStringUTFChars(output_dir, nullptr);

    if (!game_dir_c || !output_dir_c) {
        if (game_dir_c) env->ReleaseStringUTFChars(game_dir, game_dir_c);
        if (output_dir_c) env->ReleaseStringUTFChars(output_dir, output_dir_c);
        return -1;
    }

    // Convert sys_modules String[] to vector<string>
    std::vector<std::string> sys_mods;
    if (sys_modules) {
        jsize len = env->GetArrayLength(sys_modules);
        for (jsize i = 0; i < len; ++i) {
            jstring str = (jstring)env->GetObjectArrayElement(sys_modules, i);
            if (str) {
                const char* cstr = env->GetStringUTFChars(str, nullptr);
                if (cstr) {
                    sys_mods.push_back(cstr);
                    env->ReleaseStringUTFChars(str, cstr);
                }
                env->DeleteLocalRef(str);
            }
        }
    }

    LOGI("Starting preparation: game_dir=%s output_dir=%s sys_modules=%zu", game_dir_c, output_dir_c, sys_mods.size());

    sotc::loader::LinkModulesOptions opts;
    opts.game_dir = game_dir_c;
    opts.output_dir = output_dir_c;
    opts.verbose = true;
    opts.sys_modules = sys_mods;

    auto result = sotc::loader::LinkModulesWithProgress(opts, [&](float progress, const std::string& msg) {
        LOGI("Progress: %.0f%% - %s", progress * 100.0f, msg.c_str());
    });

    env->ReleaseStringUTFChars(game_dir, game_dir_c);
    env->ReleaseStringUTFChars(output_dir, output_dir_c);

    if (!result.success) {
        LOGE("Preparation failed: %s", result.error.c_str());
        if (error_sb && !result.error.empty()) {
            jclass sb_class = env->GetObjectClass(error_sb);
            jmethodID append_id = env->GetMethodID(sb_class, "append", "(Ljava/lang/String;)Ljava/lang/StringBuilder;");
            jstring err_str = append_id ? env->NewStringUTF(result.error.c_str()) : nullptr;
            if (err_str) {
                jobject ret = env->CallObjectMethod(error_sb, append_id, err_str);
                if (ret) env->DeleteLocalRef(ret);
                env->DeleteLocalRef(err_str);
            }
            if (env->ExceptionCheck()) env->ExceptionClear();
            env->DeleteLocalRef(sb_class);
        }
        return -2;
    }

    LOGI("Preparation succeeded: boot_image=%s size=%llu entry=0x%llx",
         result.boot_image_path.c_str(), static_cast<unsigned long long>(result.image_size),
         static_cast<unsigned long long>(result.entry_point));
    return 0;
}
