/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * A17 moved SetTaskProfiles() fully into C++: libprocessgroup only exports the
 * std::span / std::initializer_list overloads
 *
 *     _Z15SetTaskProfilesiNSt3__14spanIKNS_17basic_string_view...
 *     _Z15SetTaskProfilesiSt16initializer_list...
 *
 * and dropped the plain-C `SetTaskProfiles` symbol. The stock MTK
 * hwcomposer.mt6893 blob (and a few other ColorOS 13.1 blobs) still reference
 * the removed plain-C symbol, so dlopen() of the blob fails with
 *
 *     cannot locate symbol "SetTaskProfiles" referenced by hwcomposer.mt6893.so
 *
 * This library re-exports a compatible plain-C `SetTaskProfiles`. It is made a
 * DT_NEEDED entry of just those blobs by processgroup_compat/patch_consumers.sh,
 * so the AOSP libprocessgroup is left untouched and no other process is
 * affected.
 *
 * The stub is a no-op returning success. The stock symbol is `extern "C"` and
 * only ever consulted to move a thread into a cgroup task profile; the MTK
 * hwcomposer keeps working without it (verified on-device: composer stays
 * running and the display comes up).
 */
_Bool SetTaskProfiles(unsigned int uid, const void *profiles, _Bool use_clone);

_Bool SetTaskProfiles(unsigned int uid, const void *profiles, _Bool use_clone) {
    (void)uid;
    (void)profiles;
    (void)use_clone;
    return 1;
}
