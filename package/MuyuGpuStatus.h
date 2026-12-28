// SPDX-License-Identifier: MIT
// The GPU and Metal plugin state the boot status panel shows. GpuPowerProbe.cpp fills it on request (its counters are
// internal to that file); LegacyDisplayProbe27.cpp only reads it.
#ifndef MUYU_GPU_STATUS_H
#define MUYU_GPU_STATUS_H
#include <stdint.h>
struct MuyuGpuStatus {
    int32_t addon_stage, addon_status, addon2_stage, addon2_status;
    int32_t addon_files, addon_written, addon_same, addon_failed, addon_error;
    int32_t bundle_protected, bundle_protect_error;
    uint32_t power_stage;
    int32_t metal_stage, metal_status, metal_kext, metal_registered, heartbeat;
    // What the processes that reached the accelerator driver did (the driver's diagnostic view).
    uint32_t opens, busy, bad, closes, calls, last_selector, last_status;
    uint32_t name_reads, property_reads;
    char opener[3][17];     // latest connections, newest first
    char reader[3][17];     // latest property readers, newest first
    char name_reader[17];   // latest reader of MetalPluginName
    char report[64], report2[64];
    uint32_t exec_total, vn_plugin, vn_bundle, vn_original;
    char vn_plugin_proc[17];
    char exec_names[6][9];  // the newest six programs exec'd, newest first
    uint64_t exec_ticks[6]; // their mach times (panelSeconds gives the second)
    uint32_t exec_cfprefsd; // how often cfprefsd itself has exec'd
    uint32_t row_count;
    char rows[8][48];       // the latest kernel GPU rows (boot_progress_ext)
    char wide[2][112];
};
extern "C" MuyuGpuStatus muyu_gpu_status;
extern "C" void muyu_gpu_status_refresh(void);

// One exit of the boot, as kern_proc.c records it (patches/xnu-27/zz-muyu-display-trace.patch): signal deaths and
// session-leader exits, with the family coordinates the panel needs to correlate an orphanpg hangup.
struct MuyuExitView {
    int32_t pid, ppid, sid, pgid, status;
    uint32_t reason, flags;   // flags bit 0: the exit was a session leader
    char name[17];
    uint64_t code, at;
};
static_assert(sizeof(MuyuExitView) == 64, "muyu_exit_view layout");
extern "C" int muyu_exit_record_snapshot(MuyuExitView *, unsigned *);
extern "C" {
extern volatile uint32_t muyu_orphanpg_count;
extern volatile int32_t muyu_orphanpg_last_pgrp;
extern volatile int32_t muyu_orphanpg_pids[8];
extern volatile uint32_t muyu_orphanpg_pid_count;
}
// One entry per exec above: the mach time it happened, for the exec timeline; plus how often
// cfprefsd itself has exec'd (the daemon whose absence stalls the GUI processes on their first
// preference read).
extern "C" {
extern volatile uint64_t gExecTicks[6];
extern volatile uint32_t gExecCfprefsd;
}

// The newest user-client open attempts (IOUserClient.cpp is_io_service_open_extended, written from the kernel patch
// muyu-macos-open-trace.patch): the process that asked, the provider's class name, the open type and the result.
struct MuyuOpenRecord {
    int32_t type;
    int32_t result;
    char proc[17];
    char service[24];
};
#define MUYU_OPEN_RECORDS 512
extern "C" {
extern struct MuyuOpenRecord muyu_open_records[MUYU_OPEN_RECORDS];
extern volatile uint32_t muyu_open_record_next;
}

// One matching query (IOServiceGetMatchingServices): the asking process and the serialized
// matching dictionary, truncated. A process waiting for a service to appear is sleeping inside
// this call, so the dictionary names what it waits for.
struct MuyuMatchRecord {
    char proc[17];
    char dict[168];
};
#define MUYU_MATCH_RECORDS 16
extern "C" {
extern struct MuyuMatchRecord muyu_match_records[MUYU_MATCH_RECORDS];
extern volatile uint32_t muyu_match_record_next;
/* The GUI processes' (WindowServer/loginwindow) own queries, kept apart from the shared ring. */
extern struct MuyuMatchRecord muyu_gui_match_records[8];
extern volatile uint32_t muyu_gui_match_next;
extern volatile uint32_t muyu_gui_match_count;
}
#endif
