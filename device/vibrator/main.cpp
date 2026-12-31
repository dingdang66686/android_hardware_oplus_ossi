/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */
#define LOG_TAG "vibrator-ossi"

#include "Vibrator.h"

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <log/log.h>

using aidl::android::hardware::vibrator::ossi::Vibrator;

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(0);

    auto vibrator = ndk::SharedRefBase::make<Vibrator>();
    const std::string instance = std::string("android.hardware.vibrator.IVibrator") + "/default";
    binder_status_t status =
            AServiceManager_addService(vibrator->asBinder().get(), instance.c_str());
    if (status != STATUS_OK) {
        ALOGE("failed to register %s: %d", instance.c_str(), status);
        return 1;
    }
    ALOGI("registered %s", instance.c_str());

    ABinderProcess_joinThreadPool();
    return 0;
}
