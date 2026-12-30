/* SPDX-FileCopyrightText: 2026 Ingo Ruhnke */
/* SPDX-License-Identifier: GPL-3.0-or-later */

#define _GNU_SOURCE
#include "vr_wear.h"

#ifdef A10_OPENVR
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>
#include <openvr/openvr_capi.h>

/* The header only declares these for the library's own C++ build. */
extern intptr_t VR_InitInternal(EVRInitError *error, EVRApplicationType type);
extern void VR_ShutdownInternal(void);
extern intptr_t VR_GetGenericInterface(const char *version, EVRInitError *error);

enum { SAMPLE = 1, SENSOR = 2, COVERED = 4, STANDBY_KNOWN = 8, STANDBY = 16 };

static int report_fd = -1;
static pid_t reporter;
static int last;
static bool seen_covered, announced;

void vr_wear_start(void)
{
    int ends[2];
    char *args[] = {(char *)"/proc/self/exe", (char *)"--openvr-wear", NULL};
    posix_spawn_file_actions_t actions;
    last = 0;
    seen_covered = announced = false;
    if (reporter || pipe2(ends, O_CLOEXEC) < 0) return;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, ends[1], STDOUT_FILENO);
    int failed = posix_spawn(&reporter, args[0], &actions, NULL, args, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    if (failed) {
        fprintf(stderr, "VR: cannot read the proximity sensor\n");
        reporter = 0;
        close(ends[0]);
        return;
    }
    report_fd = ends[0];
    fcntl(report_fd, F_SETFL, O_NONBLOCK);
}

void vr_wear_stop(void)
{
    if (reporter) {
        kill(reporter, SIGTERM);
        waitpid(reporter, NULL, 0);
        reporter = 0;
    }
    if (report_fd >= 0) close(report_fd);
    report_fd = -1;
    last = 0;
}

int vr_wear_poll(void)
{
    unsigned char byte;
    ssize_t n;
    if (report_fd < 0) return -1;
    while ((n = read(report_fd, &byte, 1)) == 1) last = byte;
    if (n == 0) {   /* it has ended */
        vr_wear_stop();
        return -1;
    }
    if (last & COVERED) seen_covered = true;
    /* A sensor that never reads as covered is stuck or not there. */
    int worn = (last & SENSOR) && seen_covered ? (last & COVERED) != 0
             : !(last & SENSOR) && (last & STANDBY_KNOWN) ? !(last & STANDBY) : -1;
    if (worn >= 0 && !announced) {
        fprintf(stderr, "VR: auto follows the %s\n", last & SENSOR ? "proximity sensor" : "standby state");
        announced = true;
    }
    return worn;
}

int vr_wear_report(void)
{
    static const char *const libraries[] = {
        "libuuid.so.1", "libGL.so.1", "libEGL.so.1", "libvulkan.so.1"};
    char table[128];
    EVRInitError error = EVRInitError_VRInitError_None;
    int sent = -1;
    for (int i = 0; i < 4; ++i) dlopen(libraries[i], RTLD_NOW | RTLD_GLOBAL);
    VR_InitInternal(&error, EVRApplicationType_VRApplication_Background);
    if (error != EVRInitError_VRInitError_None) return 1;
    snprintf(table, sizeof table, "FnTable:%s", IVRSystem_Version);
    struct VR_IVRSystem_FnTable *system = (void *)VR_GetGenericInterface(table, &error);
    if (!system || error != EVRInitError_VRInitError_None) return 1;
    pid_t parent = getppid();
    while (getppid() == parent) {
        struct VREvent_t event;
        ETrackedPropertyError failed = ETrackedPropertyError_TrackedProp_Success;
        int byte = SAMPLE;
        while (system->PollNextEvent(&event, sizeof event)) {}
        bool sensor = system->GetBoolTrackedDeviceProperty(
            k_unTrackedDeviceIndex_Hmd,
            ETrackedDeviceProperty_Prop_ContainsProximitySensor_Bool, &failed);
        if (failed != ETrackedPropertyError_TrackedProp_Success) {
            byte = 0;
        } else if (sensor) {
            VRControllerState_t state = {0};
            byte |= SENSOR;
            if (system->GetControllerState(k_unTrackedDeviceIndex_Hmd, &state, sizeof state) &&
                (state.ulButtonPressed & (1ull << EVRButtonId_k_EButton_ProximitySensor)))
                byte |= COVERED;
        } else {
            EDeviceActivityLevel level =
                system->GetTrackedDeviceActivityLevel(k_unTrackedDeviceIndex_Hmd);
            if (level != EDeviceActivityLevel_k_EDeviceActivityLevel_Unknown) byte |= STANDBY_KNOWN;
            if (level == EDeviceActivityLevel_k_EDeviceActivityLevel_Standby) byte |= STANDBY;
        }
        if (byte && byte != sent) {
            unsigned char out = (unsigned char)byte;
            if (write(STDOUT_FILENO, &out, 1) != 1) break;
            sent = byte;
        }
        usleep(20000);
    }
    VR_ShutdownInternal();
    return 0;
}
#else
void vr_wear_start(void) {}
void vr_wear_stop(void) {}
int vr_wear_poll(void) { return -1; }
int vr_wear_report(void) { return 1; }
#endif
