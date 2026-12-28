// SPDX-License-Identifier: BSD-2-Clause-Patent
// Adapted from UniXNU-sheng 1dea4c6533b7d178e31292dac2dd1970ceebf487.
// Muyu 24A446: firmware GOP only, using the original display family lifecycle.
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOWorkLoop.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSSerialize.h>
#include <libkern/c++/OSData.h>
#include <kern/task.h>
#include "OriginalLegacyFramebufferABI.h"
#include "SmpS0Probe.h"
#include "Touch27Latency.h"
#include <sys/proc.h>
#include <pexpert/pexpert.h>
#include <mach/kmod.h>
#include <machine/machine_routines.h>
#include <stdarg.h>
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#include "BootProgressCore.h"
#include "BootProgressDisplay.h"
#include "MuyuGpuStatus.h"
#pragma clang diagnostic pop
extern "C" kmod_info_t g_kernel_kmod_info;
extern "C" void native_legacy_display_static_init(void) __asm__("__GLOBAL__sub_I_NativeLegacyDisplay.cpp");
extern "C" IOService *native_legacy_display_allocate(void);
extern "C" void native_gop_presenter_static_init(void) __asm__("__GLOBAL__sub_I_NativeGOPPresenter.cpp");
extern "C" IOService *native_gop_presenter_create(void);
extern "C" void native_gop_presenter_set_source(IOService *, IOService *);
extern "C" bool native_gop_gpu_offer(IOService *, void *, IOMemoryDescriptor *, uint64_t, uint32_t, uint32_t, uint32_t);
extern "C" void muyu_buttons27_start();
extern "C" bool muyu_buttons27_status(char *, size_t, unsigned);
extern "C" void muyu_buttons_probe(void);
extern "C" void muyu_touch27_start();
extern "C" void native_hid_input_probe(void);
extern "C" void sheng_backlight_probe(void);
extern "C" void uke_sleep_probe(void) __attribute__((weak_import));
extern "C" int native_ufs_boot_guard_clear(void) __attribute__((weak_import));
extern "C" void uke_video_probe(void);
extern "C" bool muyu_touch27_status(char *, size_t, unsigned);
extern "C" {
extern volatile uint32_t native_touch_hid_reports, native_touch_seq, native_touch_count;
extern volatile int native_hid_input_results[8];
extern volatile uint32_t native_touch_send_stats[4];
extern volatile uint32_t native_hid_touch_evdrv;
extern volatile uint32_t native_touch_hid_enter, native_touch_hid_bhr, native_touch_mouse_x, native_touch_mouse_y, native_touch_mouse_btn;
extern char native_hid_input_props[1024];
void muyu_touch27_mini_nvt(char *, size_t);
}
// The board archive uses IOKit flags, which hide this kernel-private declaration.
extern "C" void thread_terminate_self(void);
static IOService *pendingLegacyDisplay;
static IOService *activeGOPNub;
static IOService *gpuHandoffPresenter;
static IOService *activeLegacyDisplay;
static IORegistryEntry *unitScaleChosen;
static bool unitScaleAdded,unitRotationAdded;
static void finishUnitScalePolicy(bool keep) {
    if(unitScaleChosen && !keep) {
        if(unitScaleAdded)unitScaleChosen->removeProperty("display-scale");
        if(unitRotationAdded)unitScaleChosen->removeProperty("display-rotation");
    }
    OSSafeReleaseNULL(unitScaleChosen);unitScaleAdded=false;unitRotationAdded=false;
}
static bool publishOrMatchWord(IORegistryEntry *entry,const char *key,uint32_t value,bool &added) {
    OSObject *previous=entry->getProperty(key);
    if(previous) {
        OSData *data=OSDynamicCast(OSData,previous);uint32_t word=0;
        if(!data || data->getLength()!=sizeof(word))return false;
        memcpy(&word,data->getBytesNoCopy(),sizeof(word));return word==value;
    }
    OSData *data=OSData::withBytes(&value,sizeof(value));
    bool result=data && entry->setProperty(key,data);OSSafeReleaseNULL(data);added=result;return result;
}
extern "C" {
volatile uint32_t native_legacy_stage;
volatile int native_legacy_meta_status=-1;
volatile uint32_t native_legacy_init_result,native_legacy_start_result,native_legacy_probe_match;
volatile uint32_t native_legacy_parent_match,native_legacy_object_size,native_legacy_released;
volatile uint64_t native_legacy_object,native_legacy_nub,native_legacy_workloop;
volatile uint32_t native_legacy_guard_slot;
volatile uint64_t native_legacy_guard_object,native_legacy_guard_caller;
volatile int native_legacy_surface_status=-1;
volatile uint32_t native_legacy_surface_found;
volatile uint64_t native_legacy_video_base,native_legacy_video_bytes;
volatile uint64_t native_legacy_gop_map,native_legacy_gop_virtual,native_legacy_gop_physical,native_legacy_gop_bytes;
volatile uint32_t native_legacy_gop_width,native_legacy_gop_height;
volatile uint32_t native_legacy_registration_calls,native_legacy_properties_length;
volatile uint32_t native_legacy_dt_attached;
volatile int native_legacy_unit_scale_status=-1;
volatile uint32_t native_legacy_unit_scale_calls,native_legacy_chosen_scale,native_legacy_chosen_rotation;
volatile uint32_t native_legacy_pm_stage,native_legacy_pm_calls,native_legacy_pm_callbacks,native_legacy_pm_ordinal;
volatile int native_legacy_pm_status=-1;
volatile uint32_t native_legacy_swap_validation_calls,native_legacy_swap_validation_result,native_legacy_swap_validation_reason;
volatile uint32_t native_legacy_swap_accepted_count,native_legacy_swap_rejected_count,native_legacy_rej_reason;
volatile uint64_t native_legacy_swap_request,native_legacy_swap_surface;
volatile uint32_t native_legacy_transfer_calls;
volatile int native_legacy_transfer_status=-1;
volatile uint64_t native_legacy_transfer_bytes,native_legacy_transfer_request;
extern volatile uint64_t native_legacy_swap_timeouts;
volatile uint32_t native_legacy_retirement_calls;
volatile uint64_t native_legacy_retired_current,native_legacy_retired_pending;
char native_legacy_properties[4096];
volatile uint32_t native_legacy_client_calls,native_legacy_client_type;
volatile int native_legacy_client_pid,native_legacy_client_status=-1;
volatile uint64_t native_legacy_client_task,native_legacy_client_object;
char native_legacy_client_class[64];
extern kern_return_t OSKextLoadKextWithIdentifier(const char *);
static volatile uint32_t native_legacy_prepare_calls;
static bool displayTrace;
static bool displayConsoleReleased;
static bool displayTransferSucceeded;
static unsigned logoStatusFrames;
// Uke alignment (reference LegacyDisplayProbe.cpp:322-338): stop XNU's text console drawing
// into the GOP framebuffer once the display stack presents its first frame.
// offline-legacy-noconsole=1 mutes the screen console only; msgbuf logging continues.
extern "C" int disableConsoleOutput;
static int nativeLegacyConsoleMuted;
static void native_legacy_mute_console(void) {
    unsigned enabled=0;
    PE_parse_boot_argn("offline-legacy-noconsole",&enabled,sizeof(enabled));
    if(enabled!=1 || nativeLegacyConsoleMuted)return;
    nativeLegacyConsoleMuted=1;
    IOLog("Muyu: screen console muted after the first frame\n");
    disableConsoleOutput=1;
}
void muyu_logo_process_snapshot(unsigned, int *, int *, unsigned *, unsigned *, uint64_t *, unsigned *, unsigned *);
void boot_process_capture(void);
void boot_process_snapshot(void);
void boot_ui_trace_main_snapshot(void);
void muyu_logo_prepare_ui_sample(unsigned, unsigned, unsigned, unsigned);
extern char boot_process_rows[10][120];
extern char boot_ui_trace_rows[14][120], boot_ui_trace_label[120];
extern char boot_ui_workloop_rows[15][120];
extern char muyu_logo_container_rows[2][120];
extern volatile unsigned boot_process_passes, boot_process_busy;
// The window server's parked mach_msg2 registers (BootProcessProbe.c samples them once).
extern uint64_t muyu_ws_msg[10];
extern uint32_t muyu_ws_msg_hdr[16];
extern volatile uint32_t muyu_ws_msg_state;

// Uke's 24A446 trace observes these selectors on either side of the client lock.
static constexpr unsigned displaySelectors[] = {3, 4, 5, 6, 72};
void muyu_set_display_method_trace(void (*)(IOUserClient *, uint32_t, uint32_t, bool));
static struct {
    unsigned entered, returned, failed, lastError;
} displayMethods[sizeof(displaySelectors) / sizeof(displaySelectors[0])];

// Every method call any process makes on a framebuffer user client, and the newest selector (the five above are the
// ones the 24A446 trace named; a newer client may call others first).
static volatile uint32_t displayAnyCalls, displayLastSelector, displayAnyError;

__attribute__((noinline)) void muyu_display_method_trace(IOUserClient *client, uint32_t selector,
                                                        uint32_t result, bool returned) {
    if (!displayTrace || !client->metaCast("IOMobileFramebufferUserClient")) return;
    if (!returned) {
        __atomic_add_fetch(&displayAnyCalls, 1, __ATOMIC_RELAXED);
        __atomic_store_n(&displayLastSelector, selector, __ATOMIC_RELAXED);
    } else if (result) {
        __atomic_store_n(&displayAnyError, result, __ATOMIC_RELAXED);
    }
    for (unsigned i = 0; i < sizeof(displaySelectors) / sizeof(displaySelectors[0]); ++i) {
        if (selector != displaySelectors[i]) continue;
        auto &method = displayMethods[i];
        if (!returned) {
            __atomic_add_fetch(&method.entered, 1, __ATOMIC_RELAXED);
        } else {
            if (result) {
                __atomic_store_n(&method.lastError, result, __ATOMIC_RELAXED);
                __atomic_add_fetch(&method.failed, 1, __ATOMIC_RELAXED);
            }
            __atomic_add_fetch(&method.returned, 1, __ATOMIC_RELEASE);
        }
        break;
    }
}

static bool logoUiHistoryEnabled() {
    unsigned enabled = 0;
    return PE_parse_boot_argn("muyu-logo-ui-history", &enabled, sizeof(enabled)) && enabled == 1;
}

static void logoProcessWorker(void *, wait_result_t) {
    // User stack reads may fault. Keep them off the worker that publishes the panel.
    if (logoUiHistoryEnabled()) {
        const uint64_t started = mach_absolute_time();
        constexpr unsigned samples[] = {180, 270, 360, 450};
        unsigned elapsed = 0;
        for (unsigned seconds : samples) {
            if (seconds > elapsed) IOSleep((seconds - elapsed) * 1000);
            uint64_t ns;
            absolutetime_to_nanoseconds(mach_absolute_time() - started, &ns);
            elapsed = static_cast<unsigned>(ns / 1000000000);
            if (elapsed > 480) break;
            if (elapsed > seconds + 15) continue; // Do not cluster overdue samples after a slow walk.
            muyu_logo_prepare_ui_sample(elapsed,
                __atomic_load_n(&logoStatusFrames, __ATOMIC_ACQUIRE),
                unsigned(native_legacy_swap_accepted_count), unsigned(native_legacy_retirement_calls));
            boot_process_capture();
            absolutetime_to_nanoseconds(mach_absolute_time() - started, &ns);
            elapsed = static_cast<unsigned>(ns / 1000000000);
        }
        thread_terminate_self();
        return;
    }
    // No UI history: one capture every 10 s for as long as the system runs, so the panel's WindowServer thread rows stay
    // live. boot_process_capture() refuses re-entry and walks with PROC_NOWAITTRANS; the renderer only copies the last result.
    IOSleep(15000);
    for (;;) {
        boot_process_capture();
        IOSleep(10000);
    }
}

// ---------------------------------------------------------------- boot status panel (macOS)
// Until the window server presents its first frame the kernel owns the screen: it clears the loader's picture and shows
// the boot from one place, refreshed until the frame comes. Colours are the scanout's 0x00RRGGBB, on black.
static constexpr uint32_t kPanelText = 0x00e8ecf1, kPanelMuted = 0x008494a8, kPanelBand = 0x00161e2b;
static constexpr uint32_t kPanelAccent = 0x005cb8ff, kPanelGood = 0x003ddc84, kPanelWarn = 0x00ffb020;
static constexpr uint32_t kPanelBad = 0x00ff5252;

// The exit records of kern_proc.c (patches/xnu-27/zz-muyu-display-trace.patch): the layout lives in
// MuyuGpuStatus.h (64 bytes, shared with the kernel).
using MuyuExitView = ::MuyuExitView;
static_assert(sizeof(MuyuOpenRecord) == 52, "muyu_open_record layout");
extern "C" int muyu_exit_record_snapshot(MuyuExitView *, unsigned *);
static int liveLogoProcess(int pid);

static unsigned panelSeconds(uint64_t ticks) {
    uint64_t ns = 0;
    absolutetime_to_nanoseconds(ticks, &ns);
    return static_cast<unsigned>(ns / 1000000000ULL);
}

static const char *panelName(const char *name) {
    return name[0] ? name : "-";
}

// The font reaches 119 columns of the scanout; a band covers the whole width so a header does not stop at two thirds.
// Paint it once, before the row's text: it erases the text cells it crosses.
static void panelBand(bp_display &panel, unsigned row, uint32_t color) {
    if (!panel.bound || (row + 1) * 14 * panel.scale >= panel.height) return;
    const uintptr_t base = panel.frame + static_cast<uintptr_t>(row * 14 * panel.scale) * panel.stride;
    for (unsigned y = 0; y < 14 * panel.scale; ++y)
        for (unsigned x = 0; x < panel.width; ++x)
            *(volatile uint32_t *)(base + static_cast<uintptr_t>(y) * panel.stride + static_cast<uintptr_t>(x) * 4) = color;
}

static void panelText(bp_display &panel, unsigned row, const char *text, uint32_t color) {
    bp_line_bg(&panel, row, text, color, 0);
}

// " TITLE ----": a section heading across the columns.
static void panelSection(bp_display &panel, unsigned row, const char *title) {
    char line[BP_COLS];
    const int used = snprintf(line, sizeof line, " %s ", title);
    for (int i = used > 0 && used < BP_COLS - 1 ? used : 0; i < BP_COLS - 1; ++i) line[i] = '-';
    line[BP_COLS - 1] = 0;
    panelText(panel, row, line, kPanelAccent);
}

static const char *panelSignal(unsigned signal) {
    static const char *const names[] = {"0", "SIGHUP", "SIGINT", "SIGQUIT", "SIGILL", "SIGTRAP", "SIGABRT", "SIGEMT",
                                        "SIGFPE", "SIGKILL", "SIGBUS", "SIGSEGV", "SIGSYS", "SIGPIPE", "SIGALRM", "SIGTERM"};
    return signal < sizeof names / sizeof names[0] ? names[signal] : "SIG?";
}

// The exit reason namespaces of bsd/sys/reason.h, as macOS 27.3 numbers them.
static const char *panelNamespace(unsigned reason) {
    static const char *const names[] = {"none", "JETSAM", "SIGNAL", "CODESIGNING", "HANGTRACER", "TEST", "DYLD", "LIBXPC",
                                        "OBJC", "EXEC", "SPRINGBOARD", "TCC", "REPORTCRASH", "COREANIMATION", "AGGREGATED",
                                        "RUNNINGBOARD", "SKYWALK", "SETTINGS", "LIBSYSTEM", "FOUNDATION", "WATCHDOG", "METAL",
                                        "WATCHKIT", "GUARD", "ANALYTICS", "SANDBOX", "SECURITY", "ENDPOINTSECURITY", "PAC"};
    return reason < sizeof names / sizeof names[0] ? names[reason] : "?";
}

// Every live process, by a proc_find scan that does not depend on proc_iterate (which can wait). The lines carry as many
// "pid:name" items as fit; the answer is the number of processes, with or without a line of their own.
static unsigned panelProcessList(char (*lines)[BP_COLS], unsigned maxLines) {
    unsigned count = 0, row = 0, col = 0;
    char item[48];
    if (!maxLines) return 0;
    lines[0][0] = 0;
    for (int pid = 1; pid <= 999; ++pid) {
        proc_t p = proc_find(pid);
        if (!p) continue;
        const char *name = proc_best_name(p);
        if (!name || !name[0]) name = "?";
        proc_rele(p);
        ++count;
        if (row >= maxLines) continue;
        int n = snprintf(item, sizeof item, "%s%d:%s", col ? " " : "", pid, name);
        if (n <= 0) continue;
        if (col && col + (unsigned)n >= BP_COLS - 1) {
            lines[row][col] = 0;
            ++row;
            if (row >= maxLines) break;
            col = 0;
            n = snprintf(item, sizeof item, "%d:%s", pid, name);
        }
        if (n > 0 && (unsigned)n < sizeof item && col + (unsigned)n < BP_COLS) {
            memcpy(lines[row] + col, item, (size_t)n);
            col += (unsigned)n;
            lines[row][col] = 0;
        }
    }
    for (unsigned i = col ? row + 1 : row; i < maxLines; ++i) lines[i][0] = 0;
    return count;
}

// ---- User-space diagnostic reader (round 23) ---------------------------------------
// A root LaunchDaemon in the Data seed writes sample/ioreg text to wsdiag.txt on the Data
// mount point. A dedicated kernel thread (never the capture worker, never holding a task or
// thread lock) reads it into a seqlock-protected buffer; drawDiagPage shows it 42 lines per
// page on a 6-second cadence, with a compact WindowServer status row at the bottom.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wvisibility"
#include <sys/namei.h>
#include <sys/vnode.h>
#include <sys/uio.h>
#include <sys/kauth.h>
#include <sys/vfs_context.h>
#pragma clang diagnostic pop


static char gDiagText[49152];
static volatile unsigned gDiagLen;
static volatile int gDiagStatus;
static volatile unsigned gDiagSeq;
static volatile unsigned gDiagPages = 1;
static volatile int gDiagRc0 = 0, gDiagRc1 = 0, gDiagRc2 = 0, gDiagLogRc = -999, gDiagEtcRc = -999, gDiagPathIdx = -1;
extern "C" volatile int sheng_software_aes_state;
extern "C" volatile int sheng_ethernet_state;

// Read a small text file with the kernel context and IO_NOAUTH (mirrors kern_exec.c's proven addon I/O).
static int diagReadFile(const char *path, char *buf, unsigned cap, unsigned *outLen) {
    vfs_context_t ctx = vfs_context_kernel();
    vnode_t vp = nullptr;
    const int rc = vnode_lookup(path, 0, &vp, ctx);
    if (rc || !vp) {
        if (vp) vnode_put(vp);
        return rc ? rc : 999;
    }
    int64_t resid = (int64_t)cap - 1;
    const int r = vn_rdwr_64(UIO_READ, vp, (uint64_t)(uintptr_t)buf, (int64_t)cap - 1, 0,
                             UIO_SYSSPACE, 0x8000 /*IO_NOAUTH*/, vfs_context_ucred(ctx), &resid, (struct proc *)nullptr);
    vnode_put(vp);
    if (r != 0) return r;
    unsigned len = (unsigned)((int64_t)cap - 1 - resid);
    if (len >= cap) len = cap - 1;
    buf[len] = 0;
    *outLen = len;
    return 0;
}

extern "C" {
struct MuyuUserThreadFrames {
    uint32_t pid, slot, thidx, nframes;
    uint64_t pc, lr, sp, fp, slide, state;
    uint64_t ret[14];
};
struct MuyuUserFramesBuf {
    uint32_t count;
    uint64_t buildTime;
    MuyuUserThreadFrames th[18];
};
extern MuyuUserFramesBuf muyu_user_frames_data;
void muyu_user_stacks_update(void);
}

extern "C" { extern volatile uint32_t native_touch_send_stats[4]; extern volatile uint32_t native_hid_open_stats[4]; }
static unsigned formatKernelUserStacks(char *out, unsigned cap) {
    muyu_user_stacks_update();
    unsigned off = 0;
    off += snprintf(out + off, cap - off, "=== KERNEL USER STACKS (FP walk, sub = addr - cacheSlide %llu) ===\n",
                    (unsigned long long)(muyu_user_frames_data.count ? muyu_user_frames_data.th[0].slide : 0));
    if (off < cap - 200) {
        int n = snprintf(out + off, cap - off, "TOUCH send=%u noDrv=%u dup=%u torn=%u | hidOpen=%u hidStart=%u disp=%u dispDig=%u\n",
                         native_touch_send_stats[0], native_touch_send_stats[1], native_touch_send_stats[2], native_touch_send_stats[3],
                         native_hid_open_stats[0], native_hid_open_stats[1], native_hid_open_stats[2], native_hid_open_stats[3]);
        if (n > 0) off += (unsigned)n;
    }
    for (uint32_t i = 0; i < muyu_user_frames_data.count && off < cap - 256; ++i) {
        const MuyuUserThreadFrames *t = &muyu_user_frames_data.th[i];
        const char *name = t->slot == 0 ? "WS" : t->slot == 1 ? "LW" : "BT";
        int n = snprintf(out + off, cap - off, "=== %s p%u th%u st=%llu frames=%u pc=%llx ===\n",
                         name, t->pid, t->thidx, (unsigned long long)t->state, t->nframes, (unsigned long long)t->pc);
        if (n > 0) off += (unsigned)n;
        n = snprintf(out + off, cap - off, " t pc_sub=%llx  pc_raw=%llx  slide=%x\n",
                     (unsigned long long)(t->pc >= t->slide ? t->pc - t->slide : t->pc),
                     (unsigned long long)t->pc, (unsigned)t->slide);
        if (n > 0) off += (unsigned)n;
        for (uint32_t k = 0; k < t->nframes && k < 14 && off < cap - 128; ++k) {
            const uint64_t a = t->ret[k];
            const uint64_t sub = a >= t->slide ? a - t->slide : a;
            n = snprintf(out + off, cap - off, "  f%02u raw=%llx sub=%llx\n",
                         k, (unsigned long long)a, (unsigned long long)sub);
            if (n > 0) off += (unsigned)n;
        }
    }
    if (muyu_user_frames_data.count == 0) {
        int n = snprintf(out + off, cap - off, "no WS/LW threads found yet\n");
        if (n > 0) off += (unsigned)n;
    }
    if (off >= cap) off = cap - 1;
    out[off] = 0;
    return off;
}

static void diagReaderWorker(void *, wait_result_t) {
    static char lbuf[10240];
    static char cbuf[12288];
    static char fbuf[16384];
    static char nbuf[8192];
    static char ubuf[14000];
    static char comb[49152];
    const char *const wpaths[] = {
        "/private/var/tmp/wsdiag.txt",
        "/Users/Shared/wsdiag.txt",
        "/Library/wsdiag.txt",
        "/System/Volumes/Data/tmp/wsdiag.txt",
    };
    for (;;) {
        unsigned clen = 0;
        comb[0] = 0;
        auto appendSec = [&](const char *title, const char *data, unsigned len, unsigned cap) {
            if (!data || !len || clen >= sizeof(comb) - 256) return;
            int n = snprintf(comb + clen, sizeof(comb) - clen, "\n%s\n", title);
            if (n > 0) clen += (unsigned)n < sizeof(comb) - clen ? (unsigned)n : sizeof(comb) - clen - 1;
            unsigned room = sizeof(comb) - 1 - clen;
            unsigned take = len < cap ? len : cap;
            if (take > room) take = room;
            memcpy(comb + clen, data, take);
            clen += take;
            comb[clen] = 0;
        };
        // 0. WS/LW user stacks + touch counters FIRST so page 1 carries them.
        {
            unsigned slen = formatKernelUserStacks(ubuf, sizeof(ubuf));
            appendSec("=== 0 WS/LW THREAD STACKS + TOUCH HID STATS ===", ubuf, slen, 18000);
        }
        // 1. High-signal os_log lines (full wrapped nmv2-err texture failure reason/mtlFmt/dims) on page 1.
        unsigned llen = 0;
        int lrc = diagReadFile("/Users/Shared/wslog.txt", lbuf, sizeof(lbuf), &llen);
        __atomic_store_n(&gDiagLogRc, lrc, __ATOMIC_RELAXED);
        char hdr1[128];
        snprintf(hdr1, sizeof hdr1, "=== 1 OSLOG NMV2-ERR WRAPPED (rc=%d, %u B) ===", lrc, llen);
        appendSec(hdr1, lbuf, llen, 8000);

        // 2. Crash report ordered symbols (faulting thread first) on page 2.
        unsigned clenFile = 0;
        int crc = diagReadFile("/Users/Shared/crashsum.txt", cbuf, sizeof(cbuf), &clenFile);
        __atomic_store_n(&gDiagRc0, crc, __ATOMIC_RELAXED);
        char hdr2[128];
        snprintf(hdr2, sizeof hdr2, "=== 2 CRASH IPS SYMBOLS (rc=%d, %u B) ===", crc, clenFile);
        appendSec(hdr2, cbuf, clenFile, 8000);

        // 3. Live SAMPLE main-thread stack for corroboration on pages 3-4.
        unsigned flen = 0;
        int frc = -1, which = -1;
        for (int i = 0; i < 4; ++i) {
            frc = diagReadFile(wpaths[i], fbuf, sizeof(fbuf), &flen);
            if (frc == 0 && flen > 0) { which = i; break; }
        }
        __atomic_store_n(&gDiagRc2, frc, __ATOMIC_RELAXED);
        __atomic_store_n(&gDiagPathIdx, which, __ATOMIC_RELAXED);
        char hdr3[128];
        snprintf(hdr3, sizeof hdr3, "=== 3 SAMPLE WS (rc=%d path=%d, %u B) ===", frc, which, flen);
        appendSec(hdr3, fbuf, flen, 8000);

        // 4. Plugin diag file (nm_v2_diag_logf file sink).
        unsigned nlen = 0;
        int nrc = diagReadFile("/Users/Shared/nmv2diag.log", nbuf, sizeof(nbuf), &nlen);
        char hdr4[128];
        snprintf(hdr4, sizeof hdr4, "=== 4 NMV2 PLUGIN DIAG (rc=%d, %u B) ===", nrc, nlen);
        appendSec(hdr4, nbuf, nlen, 5000);

        __atomic_store_n(&gDiagRc1, 0, __ATOMIC_RELAXED);

        const int status = clen ? (int)clen : -1000;
        unsigned seq = __atomic_load_n(&gDiagSeq, __ATOMIC_RELAXED);
        __atomic_store_n(&gDiagSeq, seq + 1, __ATOMIC_RELAXED);
        __asm__ volatile("dmb ish" ::: "memory");
        if (clen) memcpy(gDiagText, comb, clen);
        gDiagText[clen] = 0;
        __atomic_store_n(&gDiagLen, clen, __ATOMIC_RELAXED);
        __asm__ volatile("dmb ish" ::: "memory");
        __atomic_store_n(&gDiagStatus, status, __ATOMIC_RELEASE);
        __atomic_store_n(&gDiagSeq, seq + 2, __ATOMIC_RELEASE);
        IOSleep(3000);
    }
}

static unsigned readDiagSnapshot(char *dst, unsigned cap) {
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        const unsigned s0 = __atomic_load_n(&gDiagSeq, __ATOMIC_ACQUIRE);
        if (s0 & 1u) { IOSleep(1); continue; }
        const unsigned n = __atomic_load_n(&gDiagLen, __ATOMIC_RELAXED);
        unsigned copy = n < cap - 1 ? n : cap - 1;
        if (copy) memcpy(dst, gDiagText, copy);
        dst[copy] = 0;
        __asm__ volatile("dmb ish" ::: "memory");
        const unsigned s1 = __atomic_load_n(&gDiagSeq, __ATOMIC_ACQUIRE);
        if (s0 == s1) return copy;
    }
    dst[0] = 0;
    return 0;
}

static void drawDiagPage(bp_display &panel, unsigned elapsed, unsigned page, unsigned frames) {
    static char buf[49152];
    static char lines[640][118];
    readDiagSnapshot(buf, sizeof buf);
    unsigned nlines = 0;
    char *cur = buf;
    while (*cur && nlines < 640) {
        unsigned col = 0;
        while (*cur && *cur != '\n' && col < 114) {
            char c = *cur++;
            if (c == '\t') {
                if (col + 1 < 114) { lines[nlines][col++] = ' '; lines[nlines][col++] = ' '; }
            } else if ((unsigned char)c >= 32) {
                lines[nlines][col++] = c;
            }
        }
        while (*cur && *cur != '\n') ++cur;
        if (*cur == '\n') ++cur;
        // Drop blank lines and leading "+ " shell xtrace lines to fit real evidence into fewer pages.
        bool nonspace = false;
        for (unsigned k = 0; k < col; ++k) if (lines[nlines][k] != ' ') { nonspace = true; break; }
        if (!nonspace) continue;
        if (lines[nlines][0] == '+') continue;
        lines[nlines][col] = 0;
        ++nlines;
    }
    constexpr unsigned perPage = 42;
    const unsigned npages = nlines ? (nlines + perPage - 1) / perPage : 1;
    __atomic_store_n(&gDiagPages, npages, __ATOMIC_RELAXED);
    const unsigned pg = page % npages;
    char row[BP_COLS];
    snprintf(row, sizeof row, "  WS CRASH DIAG (ips + NMV2 + oslog)      t=%us   page %u/%u  lines %u..%u",
             elapsed, pg + 1, npages, pg * perPage + 1, (pg + 1) * perPage < nlines ? (pg + 1) * perPage : nlines);
    bp_line_bg(&panel, 0, row, 0x00ffffff, kPanelBand);
    for (unsigned i = 0; i < perPage; ++i) {
        const unsigned idx = pg * perPage + i;
        if (idx < nlines) {
            const bool head = lines[idx][0] == '=' || lines[idx][0] == '-' || lines[idx][0] == '*';
            panelText(panel, 1 + i, lines[idx], head ? kPanelAccent : kPanelText);
        } else {
            panelText(panel, 1 + i, "", kPanelText);
        }
    }
    int last = 0, exitPid = 0;
    unsigned status = 0, reason = 0, starts = 0, ends = 0;
    uint64_t code = 0;
    muyu_logo_process_snapshot(2, &last, &exitPid, &status, &reason, &code, &starts, &ends);
    snprintf(row, sizeof row, "STATUS  t=%us WS started=%u exits=%u (last=%d) frames=%u  next page in <=6s  st=%d",
             elapsed, starts, ends, last, frames, __atomic_load_n(&gDiagStatus, __ATOMIC_ACQUIRE));
    bp_line_bg(&panel, 46, row, 0x00ffffff, 0x0016221a);
}

static void drawBootPanel(bp_display &panel, unsigned frames, unsigned elapsed, unsigned tick,
                          const MuyuExitView *exits, unsigned exitCount) {
    char row[BP_COLS];
    static const char spinner[] = "|/-\\";
    // Row 0: the time and the spinner change every pass, so a photograph tells a live panel from a stopped one.
    snprintf(row, sizeof row, "  muyu   macOS 27.3 26C5035r      boot status      t=%us  %c      waiting for the first frame",
             elapsed, spinner[tick % (sizeof spinner - 1)]);
    bp_line_bg(&panel, 0, row, 0x00ffffff, kPanelBand);

    // The panel's own frame path: what the window server has asked of the display so far.
    snprintf(row, sizeof row, " DISPLAY   %ux%u   frames=%u   retired=%u   swaps ok=%u rejected=%u (last %u)   copies=%u (last 0x%x)",
             panel.width, panel.height, frames, unsigned(native_legacy_retirement_calls),
             unsigned(native_legacy_swap_accepted_count), unsigned(native_legacy_swap_rejected_count),
             unsigned(native_legacy_rej_reason), unsigned(native_legacy_transfer_calls), unsigned(native_legacy_transfer_status));
    panelText(panel, 1, row, kPanelText);
    static_assert(sizeof displaySelectors / sizeof displaySelectors[0] == 5, "five traced selectors");
    unsigned entered[5], returned[5], failed[5];
    for (unsigned i = 0; i < 5; ++i) {
        entered[i] = __atomic_load_n(&displayMethods[i].entered, __ATOMIC_RELAXED);
        returned[i] = __atomic_load_n(&displayMethods[i].returned, __ATOMIC_ACQUIRE);
        failed[i] = __atomic_load_n(&displayMethods[i].failed, __ATOMIC_RELAXED);
    }
    snprintf(row, sizeof row, " IOMFB     calls in/out/fail:  s3 %u/%u/%u  s4 %u/%u/%u  s5 %u/%u/%u  s6 %u/%u/%u  s72 %u/%u/%u  last error 0x%x",
             entered[0], returned[0], failed[0], entered[1], returned[1], failed[1], entered[2], returned[2], failed[2],
             entered[3], returned[3], failed[3], entered[4], returned[4], failed[4],
             __atomic_load_n(&displayMethods[0].lastError, __ATOMIC_RELAXED));
    panelText(panel, 2, row, kPanelText);
    // The framebuffer driver's own view of client opens (NativeLegacyDisplay::newUserClient) and every traced method call.
    snprintf(row, sizeof row, " display   client opens=%u (pid=%d type=%u status=0x%x class=%.24s)   method calls=%u last sel=%u err=0x%x",
             unsigned(native_legacy_client_calls), (int)native_legacy_client_pid, unsigned(native_legacy_client_type),
             unsigned(native_legacy_client_status), native_legacy_client_class[0] ? native_legacy_client_class : "-",
             unsigned(displayAnyCalls), unsigned(displayLastSelector), unsigned(displayAnyError));
    panelText(panel, 3, row, native_legacy_client_calls ? kPanelGood : kPanelWarn);

    // The plugin: whether the kernel installed it, whether the driver published the accelerator, and who has used either.
    panelSection(panel, 5, "GPU / METAL PLUGIN");
    muyu_gpu_status_refresh();
    const MuyuGpuStatus &g = muyu_gpu_status;
    snprintf(row, sizeof row, " addon     stage=%d status=%d   files=%d written=%d same=%d failed=%d error=%d   protected=%d (error %d)",
             g.addon_stage, g.addon_status, g.addon_files, g.addon_written, g.addon_same, g.addon_failed, g.addon_error,
             g.bundle_protected, g.bundle_protect_error);
    panelText(panel, 6, row, g.addon_failed || g.addon_error ? kPanelBad : kPanelText);
    const bool published = g.metal_registered != 0;
    snprintf(row, sizeof row, " service   publish stage=%d status=0x%x   IOGraphicsFamily load=%d   %s", g.metal_stage,
             g.metal_status, g.metal_kext, published ? "accelerator registered" : "no accelerator registered");
    panelText(panel, 7, row, published ? kPanelGood : g.metal_stage ? kPanelBad : kPanelWarn);
    snprintf(row, sizeof row, "           stages 1 kext 2 base class 3 class 4 object 5 done;   GPU probe stage=0x%x, heartbeat %s",
             g.power_stage, g.heartbeat ? "running" : "not running");
    panelText(panel, 8, row, kPanelMuted);
    snprintf(row, sizeof row, " plugin    connections opened=%u refused=%u/%u closed=%u   calls=%u (last %u, 0x%x)   newest client: %.16s",
             g.opens, g.busy, g.bad, g.closes, g.calls, g.last_selector, g.last_status, panelName(g.opener[0]));
    panelText(panel, 9, row, g.opens ? kPanelGood : kPanelText);
    snprintf(row, sizeof row, " discovery MetalPluginName read=%u (last %.16s)   property reads=%u   plugin file opened=%u (last %.16s)",
             g.name_reads, panelName(g.name_reader), g.property_reads, g.vn_plugin,
             panelName(g.vn_plugin_proc));
    panelText(panel, 10, row, g.vn_plugin ? kPanelGood : kPanelWarn);
    {
        char newest[96];
        size_t used = 0;
        for (unsigned k = 0; k < 3 && k < g.exec_total && used + 24 < sizeof newest; ++k) {
            const int n = snprintf(newest + used, sizeof newest - used, "%s%.8s(t=%us)", k ? " " : "",
                                   g.exec_names[k], panelSeconds(g.exec_ticks[(g.exec_total - 1 - k) % 6]));
            if (n < 0) break;
            used += static_cast<size_t>(n);
        }
        snprintf(row, sizeof row, " programs  exec=%u cfprefsd=%u   %s   report: %.24s", g.exec_total, g.exec_cfprefsd,
                 used ? newest : "-", g.report[0] ? g.report : "-");
        panelText(panel, 11, row, kPanelText);
    }

    // The GPU probe's own rows, as the heartbeat writes them (47 characters each).
    panelSection(panel, 13, "KERNEL GPU ROWS (the GPU probe and the accelerator driver)");
    static const char *const rowNames[6] = {"ipi", "files", "gpu", "publish", "metal", "plugin"};
    for (unsigned i = 2; i < 8; ++i) {
        snprintf(row, sizeof row, " %-8s %.47s", rowNames[i - 2], g.rows[i]);
        panelText(panel, 12 + i, row, kPanelText);
    }

    // The two processes the desktop needs: whether launchd started them and how the last one ended.
    panelSection(panel, 20, "WINDOW SERVER");
    static const char *const gui[2] = {"WindowServer", "loginwindow"};
    for (unsigned i = 0; i < 2; ++i) {
        int last = 0, exitPid = 0;
        unsigned status = 0, reason = 0, starts = 0, ends = 0;
        uint64_t code = 0;
        muyu_logo_process_snapshot(2 + i, &last, &exitPid, &status, &reason, &code, &starts, &ends);
        const bool live = liveLogoProcess(last) != 0;
        snprintf(row, sizeof row, " %-11s started=%u   %s   exits=%u   pid=%d   status=0x%x %s exit=%u   reason=%s/0x%llx",
                 gui[i], starts, live ? "running" : starts ? "not running" : "not started", ends, last, status,
                 panelSignal(status & 127u), (status >> 8) & 255u, panelNamespace(reason),
                 static_cast<unsigned long long>(code));
        panelText(panel, 21 + i, row, live ? kPanelGood : starts ? kPanelBad : kPanelWarn);
    }
    {
        // The thread summary of each (BootProcessProbe rows for boot-ui-focus=WindowServer / boot-ui-focus2=loginwindow):
        // n threads, r running, w waiting, b busy, first-thread state/priority, wait event, continuation, user PC.
        boot_process_snapshot();
        snprintf(row, sizeof row, " WS threads   %.112s", boot_process_rows[1]);
        panelText(panel, 23, row, kPanelMuted);
        snprintf(row, sizeof row, " loginthreads %.112s", boot_process_rows[2]);
        panelText(panel, 24, row, kPanelMuted);
        // The parked mach_msg2 call (BootProcessProbe samples the trap registers once). mach_msg2
        // packs its arguments: x3 low = the remote (destination) port, x1 = the option bits - the
        // r20 boot showed MACH64_SEND_MQ_CALL|RCV_MSG|RCV_SYNC_WAIT: a libxpc MQ call waiting for
        // its reply.
        const unsigned mstate = __atomic_load_n(&muyu_ws_msg_state, __ATOMIC_ACQUIRE);
        if (mstate >= 1) {
            snprintf(row, sizeof row, " WS recv    rcvport=%x opt=%llx size=%u to=%u pc=%llx",
                     (unsigned)(muyu_ws_msg[5] >> 32), (unsigned long long)muyu_ws_msg[1],
                     (unsigned)muyu_ws_msg[6], (unsigned)muyu_ws_msg[7],
                     (unsigned long long)muyu_ws_msg[8]);
        } else {
            snprintf(row, sizeof row, " WS msg2    sample pending (worker has not captured the window server yet)");
        }
        panelText(panel, 25, row, mstate >= 1 ? kPanelText : kPanelMuted);
    }

    // Every user-client open the kernel has seen: the newest four, then the first four opens of
    // WindowServer itself (512 slots hold a whole quiet boot, so its first attempts are still
    // in the ring hours later). Then the matching queries: what each process asks IOKit to
    // match - a process waiting for a service shows its wait here.
    {
        const unsigned total = __atomic_load_n(&muyu_open_record_next, __ATOMIC_ACQUIRE);
        char title[BP_COLS];
        snprintf(title, sizeof title, "IOKIT OPENS  total=%u  newest first (proc>service type result)", total);
        panelSection(panel, 26, title);
        for (unsigned line = 0; line < 2; ++line) {
            char a[BP_COLS];
            size_t used = 0;
            a[0] = 0;
            for (unsigned j = 0; j < 2; ++j) {
                const unsigned idx = line * 2 + j;
                if (idx >= total) break;
                const MuyuOpenRecord &r = muyu_open_records[(total - 1 - idx) & (MUYU_OPEN_RECORDS - 1)];
                const int n = snprintf(a + used, sizeof a - used, "  %.14s>%.20s t%x r%x", r.proc, r.service,
                                       unsigned(r.type), unsigned(r.result));
                if (n <= 0) break;
                used += static_cast<size_t>(n);
                if (used >= sizeof a - 1) break;
            }
            panelText(panel, 27 + line, a, kPanelText);
        }
        unsigned wsSeen = 0;
        char cell[4][96];
        for (unsigned k = 0; k < total && wsSeen < 4; ++k) {
            const MuyuOpenRecord &r = muyu_open_records[k & (MUYU_OPEN_RECORDS - 1)];
            if (strncmp(r.proc, "WindowServer", sizeof r.proc)) continue;
            snprintf(cell[wsSeen], sizeof cell[wsSeen], "%.13s>%.19s t%x r%x", r.proc, r.service,
                     unsigned(r.type), unsigned(r.result));
            ++wsSeen;
        }
        snprintf(row, sizeof row, " WS opens (%u)  %s", wsSeen, wsSeen ? cell[0] : "-");
        panelText(panel, 29, row, wsSeen ? kPanelGood : kPanelWarn);
        const unsigned guiTotal = __atomic_load_n(&muyu_gui_match_next, __ATOMIC_ACQUIRE);
        if (guiTotal) {
            const MuyuMatchRecord &r = muyu_gui_match_records[(guiTotal - 1) & 7];
            snprintf(row, sizeof row, " WS match last (%u): %.12s: %.88s", guiTotal, r.proc, r.dict);
            panelText(panel, 30, row, kPanelText);
            const MuyuMatchRecord &r2 = muyu_gui_match_records[(guiTotal - 2 - (guiTotal - 1)) & 7];
            (void)r2;
        } else {
            snprintf(row, sizeof row, " WS match  none - it has not queried IOKit matching yet");
            panelText(panel, 30, row, kPanelWarn);
        }
        const unsigned mtotal = __atomic_load_n(&muyu_match_record_next, __ATOMIC_ACQUIRE);
        snprintf(title, sizeof title, "MATCH QUERIES  total=%u  newest first (proc asks: dict prefix)", mtotal);
        panelSection(panel, 31, title);
        for (unsigned k = 0; k < 3; ++k) {
            char a[BP_COLS];
            if (k >= mtotal) {
                snprintf(a, sizeof a, "   -");
            } else {
                const MuyuMatchRecord &r = muyu_match_records[(mtotal - 1 - k) & (MUYU_MATCH_RECORDS - 1)];
                snprintf(a, sizeof a, "  %.14s asks: %.95s", r.proc, r.dict);
            }
            panelText(panel, 32 + k, a, k < mtotal ? kPanelText : kPanelMuted);
        }
    }

    {
        const int st = __atomic_load_n(&gDiagStatus, __ATOMIC_ACQUIRE);
        snprintf(row, sizeof row, " diag aes=%d eth=%d st=%d log=%d fs=%d",
                 (int)sheng_software_aes_state, (int)sheng_ethernet_state, st,
                 __atomic_load_n(&gDiagLogRc, __ATOMIC_RELAXED), __atomic_load_n(&gDiagEtcRc, __ATOMIC_RELAXED));
        panelText(panel, 35, row, st > 0 ? kPanelGood : kPanelMuted);
    }

    snprintf(row, sizeof row, " exits by signal or session-leader, newest first (%u recorded):", exitCount);
    panelText(panel, 36, row, kPanelMuted);
    for (unsigned i = 0; i < 3; ++i) {
        if (i < exitCount)
            snprintf(row, sizeof row, "   t=%us %.16s [%d] ppid=%d sid=%d%s %s reason=%s code=0x%llx",
                     panelSeconds(exits[i].at), exits[i].name, exits[i].pid, exits[i].ppid, exits[i].sid,
                     exits[i].flags & 1u ? " LEADER" : "", panelSignal(exits[i].status & 127),
                     panelNamespace(exits[i].reason), static_cast<unsigned long long>(exits[i].code));
        else
            snprintf(row, sizeof row, "   -");
        panelText(panel, 37 + i, row, i < exitCount ? kPanelText : kPanelMuted);
    }
    snprintf(row, sizeof row, " orphanpg SIGHUP fires=%u last pgrp=%d pids=%u/%u/%u/%u",
             unsigned(muyu_orphanpg_count), int(muyu_orphanpg_last_pgrp),
             unsigned(muyu_orphanpg_pids[0] & 0xffff), unsigned(muyu_orphanpg_pids[1] & 0xffff),
             unsigned(muyu_orphanpg_pids[2] & 0xffff), unsigned(muyu_orphanpg_pids[3] & 0xffff));
    panelText(panel, 40, row, muyu_orphanpg_count ? kPanelWarn : kPanelMuted);

    static char lines[6][BP_COLS];
    const unsigned count = panelProcessList(lines, 6);
    snprintf(row, sizeof row, "PROCESSES  live scan of pid 1..999, %u running", count);
    panelSection(panel, 42, row);
    for (unsigned i = 0; i < 6; ++i) panelText(panel, 43 + i, lines[i], kPanelText);
}

// After the desktop began to present: a short note over it while no new frame comes, as before.
static void drawStallNote(bp_display &panel, unsigned frames, unsigned quiet, unsigned elapsed) {
    char row[BP_COLS];
    snprintf(row, sizeof row, "MUYU LOGO STATUS  t=%us  no new frame for >=%us", elapsed, quiet);
    bp_line_bg(&panel, 0, row, 0x00ffffff, 0x00202020);
    snprintf(row, sizeof row, "GOP %ux%u row=%u  frames=%u  retired=%u", panel.width, panel.height, panel.stride, frames,
             unsigned(native_legacy_retirement_calls));
    bp_line_bg(&panel, 1, row, 0x00ffffff, 0x00202020);
    snprintf(row, sizeof row, "swap ok=%u rejected=%u last=%u  transfers=%u last=0x%x",
             unsigned(native_legacy_swap_accepted_count), unsigned(native_legacy_swap_rejected_count),
             unsigned(native_legacy_rej_reason), unsigned(native_legacy_transfer_calls), unsigned(native_legacy_transfer_status));
    bp_line_bg(&panel, 2, row, 0x00ffffff, 0x00202020);
    snprintf(row, sizeof row, "PID1 in process table=%s", liveLogoProcess(1) ? "yes" : "no");
    bp_line_bg(&panel, 3, row, 0x00ffffff, 0x00202020);
}

static int liveLogoProcess(int pid) {
    if (pid <= 0) return 0;
    proc_t p = proc_find(pid);
    if (!p) return 0;
    const bool live = !proc_exiting(p);
    proc_rele(p);
    return live ? pid : 0;
}

static bool bindLogoStatusPanel(bp_display &panel) {
    PE_Video video = {};
    if (PE_current_console(&video) || !video.v_width || !video.v_height || video.v_depth != 32 || video.v_rotate ||
        video.v_width != native_legacy_gop_width || video.v_height != native_legacy_gop_height ||
        video.v_baseAddr != native_legacy_gop_physical || video.v_rowBytes < video.v_width * 4 ||
        !native_legacy_gop_virtual || (native_legacy_gop_virtual & 3) || (video.v_rowBytes & 3) ||
        video.v_rowBytes > UINT32_MAX || native_legacy_gop_bytes / video.v_height != video.v_rowBytes) {
        return false;
    }
    panel.frame = native_legacy_gop_virtual;
    panel.width = (unsigned)video.v_width;
    panel.height = (unsigned)video.v_height;
    panel.stride = (unsigned)video.v_rowBytes;
    panel.scale = panel.width >= 2160 && panel.height >= 1400 ? 3 : 1;
    panel.bound = 1;
    return true;
}

static bp_display s0Panel;
static IOWorkLoop *s0Loop;
static unsigned s0Enabled;
static bool s0CopyObserved;
static uint64_t s0FirstAt, s0TouchAt;
static MuyuS0Window s0Window;
static muyu_s0_cpu_snapshot s0Samples[2];
static constexpr unsigned s0HeaderRow = 23; // Below the touch latency panel.

static void startS0Observation() {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("muyu-s0-diag", &enabled, sizeof(enabled)) || enabled != 1 ||
        !bindLogoStatusPanel(s0Panel)) return;
    unsigned logoStatus = 0;
    if (PE_parse_boot_argn("muyu-logo-status", &logoStatus, sizeof(logoStatus)) && logoStatus == 1) return;
    auto *loop = activeLegacyDisplay->getWorkLoop();
    if (!loop) return;
    s0Panel.width = s0Panel.width > 594 ? 594 : s0Panel.width;
    s0Panel.scale = 1;
    if (s0Panel.width < 570 || s0Panel.height <= 36 * 14) return;
    s0Loop = loop;
    __atomic_store_n(&s0Enabled, 1u, __ATOMIC_RELEASE);
}

static void drawS0Sample(const muyu_s0_cpu_snapshot &s, unsigned row, char label, uint64_t elapsedMs) {
    char text[BP_COLS];
    snprintf(text, sizeof(text), "%c +%llu ms online=%u boot/cpu=%d/%d ArmCpu/GIC=%u/%u SMP/secondary=%u/%u",
             label, (unsigned long long)elapsedMs, s.online, s.boot_cpu, s.current_cpu,
             s.armcpu_registered, s.gic_ready, s.smp_requested, s.secondary_started);
    bp_line_bg(&s0Panel, row++, text, 0xffffff, 0x202020);
    snprintf(text, sizeof(text), "IRQ phase=%u max-drain=%u long=%llu unhandled=%llu IPI tx/rx=%llu/%llu",
             s.irq_phase, s.longest_drain, (unsigned long long)s.long_drains, (unsigned long long)s.unhandled_spi,
             (unsigned long long)s.ipi_sent, (unsigned long long)s.ipi_received);
    bp_line_bg(&s0Panel, row++, text, 0xffffff, 0x202020);
    if (!s.cpu_context_valid) {
        bp_line_bg(&s0Panel, row, "Boot CPU register and stack snapshot unavailable", 0xffffff, 0x202020);
        return;
    }
    snprintf(text, sizeof(text), "MPIDR=%016llx VBAR=%016llx TTBR1=%016llx DAIF=%llx",
             (unsigned long long)s.mpidr, (unsigned long long)s.vbar, (unsigned long long)s.ttbr1,
             (unsigned long long)s.daif);
    bp_line_bg(&s0Panel, row++, text, 0xffffff, 0x202020);
    snprintf(text, sizeof(text), "CPU data=%016llx IRQ stack=%016llx EXC stack=%016llx",
             (unsigned long long)s.cpu_data, (unsigned long long)s.irq_stack_top,
             (unsigned long long)s.exception_stack_top);
    bp_line_bg(&s0Panel, row++, text, 0xffffff, 0x202020);
    snprintf(text, sizeof(text), "CNTVCT=%llu CNTFRQ=%llu boot Timer IRQ=%u",
             (unsigned long long)s.cntvct, (unsigned long long)s.cntfrq, s.timer_on_boot_cpu);
    bp_line_bg(&s0Panel, row++, text, 0xffffff, 0x202020);
    snprintf(text, sizeof(text), "CNTV_CTL=%llx CNTV_CVAL=%llu", (unsigned long long)s.cntv_ctl,
             (unsigned long long)s.cntv_cval);
    bp_line_bg(&s0Panel, row, text, 0xffffff, 0x202020);
}

// A successful swap replaces the pixels. Sample twice on the existing
// display gate and repaint only during the bounded notice and result windows.
extern "C" __attribute__((noinline)) void muyu_s0_cpu_present(void) {
    if (!__atomic_load_n(&s0Enabled, __ATOMIC_ACQUIRE) || !s0Loop->inGate() || !s0CopyObserved) return;
    s0CopyObserved = false;
    const uint64_t touch = __atomic_load_n(&s0TouchAt, __ATOMIC_ACQUIRE);
    if (s0Window.first && !s0Window.firstPaintsLeft && !touch) return;
    const uint64_t now = muyu_touch27_latency_now();
    const auto action = s0Window.frame(now, touch);
    switch (action) {
        case MuyuS0Window::Wait: return;
        case MuyuS0Window::FirstAndPaint:
        case MuyuS0Window::PaintFirst:
            if (action == MuyuS0Window::FirstAndPaint) {
                muyu_s0_cpu_sample(&s0Samples[0]);
                __atomic_store_n(&s0FirstAt, now, __ATOMIC_RELEASE);
            }
            s0Panel.colors[s0HeaderRow][0] = 0;
            bp_line_bg(&s0Panel, s0HeaderRow, "MUYU S0 A: first observed GOP copy, waiting for B", 0xffffff, 0x202020);
            __asm__ volatile("dsb sy" ::: "memory");
            return;
        case MuyuS0Window::Done: __atomic_store_n(&s0Enabled, 0u, __ATOMIC_RELEASE); return;
        case MuyuS0Window::LastAndPaint: muyu_s0_cpu_sample(&s0Samples[1]); break;
        case MuyuS0Window::Paint: break;
    }
    memset(s0Panel.colors, 0, sizeof(s0Panel.colors));
    bp_line_bg(&s0Panel, s0HeaderRow, "MUYU S0 CPU - two post-copy samples", 0xffffff, 0x202020);
    drawS0Sample(s0Samples[0], 24, 'A', 0);
    drawS0Sample(s0Samples[1], 30, 'B', (s0Window.last - s0Window.first) / 1000000);
    __asm__ volatile("dsb sy" ::: "memory");
}

static unsigned touchLatencyEnabled;
static uint64_t touchLatencyStart;
static uint64_t touchLatencyTimeoutBase;
static uint64_t touchLatencyFirstCopy;
static touch27_latency::Trace touchLatencyTrace;
static touch27_latency::SwapTiming touchLatencySwaps;
static unsigned touchLatencyUntracked, touchLatencyUnmatched, touchLatencyFailed, touchLatencyRetireMiss;
static Touch27Latency touchLatency[Touch27StageCount];
static bp_display touchLatencyPanel;

extern "C" uint64_t muyu_touch27_latency_now() {
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    return ns;
}

extern "C" void muyu_touch27_latency_arm() {
    if (__atomic_load_n(&s0Enabled, __ATOMIC_ACQUIRE) && !__atomic_load_n(&s0TouchAt, __ATOMIC_RELAXED)) {
        const uint64_t first = __atomic_load_n(&s0FirstAt, __ATOMIC_ACQUIRE);
        if (first) {
            const uint64_t at = muyu_touch27_latency_now();
            if (MuyuS0Window::afterIdle(first, at))
                __atomic_store_n(&s0TouchAt, at, __ATOMIC_RELEASE);
        }
    }
    if (!__atomic_load_n(&touchLatencyEnabled, __ATOMIC_ACQUIRE) ||
        __atomic_load_n(&touchLatencyStart, __ATOMIC_RELAXED)) return;
    // Only the Novatek pump publishes touch samples.
    touchLatencyTimeoutBase = native_legacy_swap_timeouts;
    __atomic_store_n(&touchLatencyStart, muyu_touch27_latency_now(), __ATOMIC_RELEASE);
}

extern "C" uint64_t muyu_touch27_latency_clock() {
    const uint64_t start = __atomic_load_n(&touchLatencyStart, __ATOMIC_ACQUIRE);
    if (!start) return 0;
    const uint64_t now = muyu_touch27_latency_now();
    return touch27_latency::inWindow(start, now) ? now : 0;
}

extern "C" void muyu_touch27_latency_sample(Touch27Stage stage, uint64_t start, uint64_t end) {
    const uint64_t window = __atomic_load_n(&touchLatencyStart, __ATOMIC_ACQUIRE);
    if (stage < Touch27StageCount && touch27_latency::spanInWindow(window, start, end))
        touchLatency[stage].record(end - start);
}

extern "C" uint64_t muyu_touch27_latency_hid_submit(uint64_t id, uint64_t at, bool down, bool move, bool up) {
    if (!touch27_latency::inWindow(__atomic_load_n(&touchLatencyStart, __ATOMIC_ACQUIRE), at)) return id;
    return touchLatencyTrace.submitGesture(id, down, move, up, at);
}

extern "C" void muyu_touch27_latency_hid_result(uint64_t id, int success, int lift) {
    const auto at = muyu_touch27_latency_clock();
    if (!at) return;
    touchLatencyTrace.finishGesture(id, success != 0, lift != 0, at);
}

extern "C" void muyu_touch27_latency_hid_cancel(uint64_t id) {
    const auto at = muyu_touch27_latency_clock();
    if (at) touchLatencyTrace.cancelGesture(id, at);
}

extern "C" void muyu_touch27_latency_queue(uint64_t started, int head, int tail) {
    if (head < 0 || tail < 0) return;
    const auto now = muyu_touch27_latency_clock();
    if (touch27_latency::spanInWindow(__atomic_load_n(&touchLatencyStart, __ATOMIC_ACQUIRE), started, now))
        touchLatencyTrace.accountQueue(started, now, head, tail);
}

static void touchLatencySync(uint64_t at) {
    const auto count = native_legacy_swap_timeouts;
    touchLatencyTrace.syncTimeouts(count, at);
    touchLatencySwaps.sync(count);
}

extern "C" void muyu_touch27_latency_validate_begin(const void *request) {
    const auto at = muyu_touch27_latency_clock();
    touchLatencySync(at);
    if (at) touchLatencyTrace.observe(request, touch27_latency::Trace::ValidateBegin, at);
}

extern "C" void muyu_touch27_latency_selected(const void *request) {
    const auto at = muyu_touch27_latency_clock();
    touchLatencySync(at);
    if (at) touchLatencyTrace.observe(request, touch27_latency::Trace::Selected, at);
}

extern "C" void muyu_touch27_latency_copy_stage(const void *request, bool completed) {
    const auto at = muyu_touch27_latency_clock();
    touchLatencySync(at);
    if (!at) return;
    using Trace = touch27_latency::Trace;
    const auto id = touchLatencyTrace.requestId(request);
    if (!touchLatencyTrace.observeId(id, completed ? Trace::CopyEnd : Trace::CopyBegin, at)) return;
    if (completed) {
        const auto row = touchLatencyTrace.readRequestId(id);
        muyu_touch27_latency_sample(Touch27Copy, row.time[Trace::CopyBegin], at);
        if (!touchLatencyFirstCopy) __atomic_store_n(&touchLatencyFirstCopy, at, __ATOMIC_RELAXED);
        const auto validated = touchLatencySwaps.markCopied(request, at);
        if (validated) muyu_touch27_latency_sample(Touch27ValidateToCopy, validated, at);
        else __atomic_add_fetch(&touchLatencyUnmatched, 1u, __ATOMIC_RELAXED);
    }
}

static void touchLatencyValidate(bool accepted, const void *request) {
    const auto now = muyu_touch27_latency_clock();
    touchLatencySync(now);
    if (!now) return;
    if (!accepted) {
        touchLatencyTrace.observe(request, touch27_latency::Trace::Rejected, now);
        return;
    }
    touchLatencyTrace.observe(request, touch27_latency::Trace::ValidateEnd, now);
    if (!touchLatencySwaps.remember(request, now)) __atomic_add_fetch(&touchLatencyUntracked, 1u, __ATOMIC_RELAXED);
}

static void touchLatencyTransfer(IOReturn status, const void *request) {
    const auto now = muyu_touch27_latency_clock();
    touchLatencySync(now);
    if (!now) return;
    if (status != kIOReturnSuccess) {
        __atomic_add_fetch(&touchLatencyFailed, 1u, __ATOMIC_RELAXED);
        touchLatencyTrace.observe(request, touch27_latency::Trace::TransferFail, now);
        return;
    }
    touchLatencyTrace.observe(request, touch27_latency::Trace::TransferDone, now);
}

extern "C" uint64_t muyu_touch27_latency_retiring(const void *request) {
    const auto now = muyu_touch27_latency_clock();
    touchLatencySync(now);
    const auto timing = touchLatencySwaps.beginRetire(request);
    if (!now) return 0;
    if (!timing.copied) __atomic_add_fetch(&touchLatencyRetireMiss, 1u, __ATOMIC_RELAXED);
    return touchLatencyTrace.beginRetire(request, now);
}

static void touchLatencyDrawResult();

extern "C" void muyu_touch27_latency_retire_end(uint64_t id) {
    const auto now = muyu_touch27_latency_clock();
    touchLatencySync(now);
    if (now) {
        using Trace = touch27_latency::Trace;
        const auto row = touchLatencyTrace.readRequestId(id);
        if (touchLatencyTrace.observeId(id, Trace::RetireEnd, now))
            muyu_touch27_latency_sample(Touch27CopyToRetire, row.time[Trace::CopyEnd], now);
    }
    // Draw after the original completion has returned and its end is recorded.
    touchLatencyDrawResult();
}

static void startTouchLatency() {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("muyu-touch-latency", &enabled, sizeof(enabled)) || enabled != 1 ||
        !bindLogoStatusPanel(touchLatencyPanel)) return;
    unsigned status = 0;
    if (PE_parse_boot_argn("muyu-logo-status", &status, sizeof(status)) && status == 1) return;
    // Limit stores to a small part of the mapped framebuffer. Keep the real stride.
    if (touchLatencyPanel.width > 600) touchLatencyPanel.width = 600;
    touchLatencyPanel.scale = 1;
    if (touchLatencyPanel.width < 600 || touchLatencyPanel.height <= 23 * 14) return;
    __atomic_store_n(&touchLatencyEnabled, 1u, __ATOMIC_RELEASE);
}

static void touchLatencyTime(char *out, size_t cap, uint64_t at, uint64_t start) {
    if (!touch27_latency::inWindow(start, at)) strlcpy(out, "not_observed", cap);
    else snprintf(out, cap, "+%llums", (unsigned long long)((at - start) / 1000000));
}

struct TouchLatencyText {
    char *out;
    unsigned capacity, used = 0;
    void append(const char *format, ...) {
        if (used >= capacity - 1) return;
        va_list args;
        va_start(args, format);
        const int written = vsnprintf(out + used, capacity - used, format, args);
        va_end(args);
        if (written < 0) return;
        const unsigned remaining = capacity - used - 1;
        used += unsigned(written) > remaining ? remaining : unsigned(written);
    }
    void event(const char *name, uint64_t at, uint64_t start) {
        char time[24];
        touchLatencyTime(time, sizeof(time), at, start);
        append("  %s %s\n", name, time);
    }
};

extern "C" __attribute__((used, noinline)) unsigned muyu_touch27_latency_report(char *out, unsigned capacity) {
    if (!out || !capacity) return 0;
    out[0] = 0;
    TouchLatencyText text{out, capacity};
    const auto start = __atomic_load_n(&touchLatencyStart, __ATOMIC_ACQUIRE);
    text.append("M6-F clock=mach_absolute_time_ns arm=%llu window_ms=45000\n", (unsigned long long)start);
    text.append("Queue snapshots=%u pending=%u event_consumed=not_observed\n",
                __atomic_load_n(&touchLatencyTrace.queueSnapshots, __ATOMIC_RELAXED),
                __atomic_load_n(&touchLatencyTrace.queuePending, __ATOMIC_RELAXED));
    const auto queue = touchLatencyTrace.readQueue();
    text.event("queue_snapshot_begin", queue.begin, start);
    text.event("queue_snapshot_end", queue.end, start);
    if (queue.begin)
        text.append("  queue_snapshot_head=%d tail=%d\n", queue.head, queue.tail);
    else
        text.append("  queue_snapshot_head=not_observed tail=not_observed\n");
    using Trace = touch27_latency::Trace;
    const char *const gestureNames[] = {"report_down", "hid_submit", "hid_first_success", "report_move",
                                       "report_up", "hid_up_success", "abandoned_before_success"};
    for (unsigned i = 0; i < Trace::gestures; ++i) {
        const auto row = touchLatencyTrace.readGesture(i);
        if (!row.id) continue;
        text.append("GESTURE id=%llu\n", (unsigned long long)row.id);
        for (unsigned stage = 0; stage < Trace::GestureStageCount; ++stage)
            text.event(gestureNames[stage], row.time[stage], start);
        text.append("  event_consumed=not_observed gesture_complete=not_observed ui_transition=not_observed\n");
    }
    const char *const requestNames[] = {"validate_begin", "validate_end", "pending_head_selected", "copy_begin", "copy_end",
                                       "transfer_done", "retire_begin", "retire_end", "rejected", "transfer_failed", "timed_out"};
    for (unsigned i = 0; i < Trace::requests; ++i) {
        const auto row = touchLatencyTrace.readRequest(i);
        if (!row.id) continue;
        text.append("DISPLAY request=%llu relation=unconfirmed copy_attempts=%u retry_pending=%u closed=%u\n",
                    (unsigned long long)row.id, row.copyAttempts, row.retryPending, row.closed);
        for (unsigned stage = 0; stage < Trace::RequestStageCount; ++stage)
            text.event(requestNames[stage], row.time[stage], start);
    }
    text.append("request_enqueue=not_observed request_dequeue=not_observed next_frame_notify=not_observed\n");
    text.append("worker_wait_begin=not_observed worker_wake=not_observed run_begin=not_observed run_end=not_observed\n");
    text.append("lock_wait=not_observed lock_owner=not_observed condition_wait=not_observed timer_wake=not_observed\n");
    text.append("uncorrelated=%u gesture_capacity=%u request_capacity=%u total_gestures=%llu total_requests=%llu\n",
                __atomic_load_n(&touchLatencyTrace.uncorrelated, __ATOMIC_RELAXED), Trace::gestures, Trace::requests,
                (unsigned long long)touchLatencyTrace.gestureTotal(), (unsigned long long)touchLatencyTrace.requestTotal());
    text.append("overflow_gesture=%u overflow_request=%u duplicate_request=%u invalid_events=%u\n",
                __atomic_load_n(&touchLatencyTrace.gestureOverflow, __ATOMIC_RELAXED),
                __atomic_load_n(&touchLatencyTrace.requestOverflow, __ATOMIC_RELAXED),
                __atomic_load_n(&touchLatencyTrace.duplicateRequests, __ATOMIC_RELAXED),
                __atomic_load_n(&touchLatencyTrace.invalidEvents, __ATOMIC_RELAXED));
    text.append("END M6-F\n");
    return text.used;
}

extern "C" void boot_log_extra_text(const char *, unsigned) __attribute__((weak_import));

extern "C" void muyu_touch27_latency_publish() {
    // Only the existing delivery sampler publishes, after the measured window.
    static bool published;
    static char report[16384];
    const auto start = __atomic_load_n(&touchLatencyStart, __ATOMIC_ACQUIRE);
    if (published || !start) return;
    const auto now = muyu_touch27_latency_now();
    if (now < start || now - start < touch27_latency::windowNs) return;
    const auto length = muyu_touch27_latency_report(report, sizeof(report));
    if (!length || length == sizeof(report) - 1) return;
    if (&boot_log_extra_text) boot_log_extra_text(report, length);
    published = activeLegacyDisplay->setProperty("MuyuTouch27Latency", report);
}

static void drawTouchLatencyTimeline(uint64_t start, unsigned page) {
    using Trace = touch27_latency::Trace;
    touch27_latency::Trace::GestureRow gesture{};
    touch27_latency::Trace::RequestRow request{};
    for (unsigned i = 0; i < Trace::gestures; ++i) {
        const auto row = touchLatencyTrace.readGesture((page + i) % Trace::gestures);
        if (row.id) { gesture = row; break; }
    }
    for (unsigned i = 0; i < Trace::requests; ++i) {
        const auto row = touchLatencyTrace.readRequest((page + i) % Trace::requests);
        if (row.id) { request = row; break; }
    }
    char text[BP_COLS], a[24], b[24], c[24];
    if (gesture.id)
        snprintf(text, sizeof(text), "GESTURE id=%llu  all times from arm", (unsigned long long)gesture.id);
    else
        strlcpy(text, "GESTURE not_observed", sizeof(text));
    bp_line_bg(&touchLatencyPanel, 14, text, 0xffffff, 0x202020);
    touchLatencyTime(a, sizeof(a), gesture.time[Trace::HidSubmit], start);
    touchLatencyTime(b, sizeof(b), gesture.time[Trace::HidSuccess], start);
    touchLatencyTime(c, sizeof(c), gesture.time[Trace::HidUp], start);
    snprintf(text, sizeof(text), "HID submit=%s first_ok=%s up_ok=%s", a, b, c);
    bp_line_bg(&touchLatencyPanel, 15, text, 0xffffff, 0x202020);
    touchLatencyTime(a, sizeof(a), gesture.time[Trace::ReportDown], start);
    touchLatencyTime(b, sizeof(b), gesture.time[Trace::ReportMove], start);
    touchLatencyTime(c, sizeof(c), gesture.time[Trace::ReportUp], start);
    snprintf(text, sizeof(text), "Report down=%s move=%s up=%s", a, b, c);
    bp_line_bg(&touchLatencyPanel, 16, text, 0xffffff, 0x202020);
    if (request.id)
        snprintf(text, sizeof(text), "DISPLAY request=%llu relation=unconfirmed copy_attempts=%u",
                 (unsigned long long)request.id, request.copyAttempts);
    else
        strlcpy(text, "DISPLAY not_observed relation=unconfirmed", sizeof(text));
    bp_line_bg(&touchLatencyPanel, 17, text, 0xffffff, 0x202020);
    touchLatencyTime(a, sizeof(a), request.time[Trace::ValidateBegin], start);
    touchLatencyTime(b, sizeof(b), request.time[Trace::ValidateEnd], start);
    touchLatencyTime(c, sizeof(c), request.time[Trace::Selected], start);
    snprintf(text, sizeof(text), "Validate begin=%s end=%s selected=%s", a, b, c);
    bp_line_bg(&touchLatencyPanel, 18, text, 0xffffff, 0x202020);
    touchLatencyTime(a, sizeof(a), request.time[Trace::CopyBegin], start);
    touchLatencyTime(b, sizeof(b), request.time[Trace::CopyEnd], start);
    touchLatencyTime(c, sizeof(c), request.time[Trace::TransferDone], start);
    snprintf(text, sizeof(text), "Copy begin=%s end=%s transfer=%s", a, b, c);
    bp_line_bg(&touchLatencyPanel, 19, text, 0xffffff, 0x202020);
    touchLatencyTime(a, sizeof(a), request.time[Trace::RetireBegin], start);
    touchLatencyTime(b, sizeof(b), request.time[Trace::RetireEnd], start);
    snprintf(text, sizeof(text), "Retire begin=%s end=%s", a, b);
    bp_line_bg(&touchLatencyPanel, 20, text, 0xffffff, 0x202020);
    bp_line_bg(&touchLatencyPanel, 21,
        "event_consumed=not_observed gesture_complete=not_observed ui_transition=not_observed", 0xffffff, 0x202020);
    const char *const missing[] = {
        "request_enqueue=not_observed request_dequeue=not_observed next_frame_notify=not_observed",
        "worker_wait_begin=not_observed worker_wake=not_observed run_begin/end=not_observed",
        "lock_wait=not_observed condition_wait=not_observed timer_wake=not_observed",
        "lock_owner=not_observed full_report=MuyuTouch27Latency (IORegistry)"
    };
    bp_line_bg(&touchLatencyPanel, 22, missing[page % 4], 0xffffff, 0x202020);
}

static void touchLatencyPresent() {
    if (!__atomic_load_n(&touchLatencyStart, __ATOMIC_ACQUIRE)) return;
    const uint64_t now = muyu_touch27_latency_now();
    static uint64_t previous;
    muyu_touch27_latency_sample(Touch27FrameGap, previous, now);
    previous = now;
}

static void touchLatencyDrawResult() {
    const uint64_t start = __atomic_load_n(&touchLatencyStart, __ATOMIC_ACQUIRE);
    if (!start) return;
    const uint64_t now = muyu_touch27_latency_now();
    if (now < start || now - start < touch27_latency::windowNs ||
        now - start >= touch27_latency::windowNs + touch27_latency::resultNs) return;
    const unsigned page = unsigned((now - start - touch27_latency::windowNs) / 1000000000ull);
    const char *const names[] = {"SPI read", "Decode", "Matrix gap", "HID gate", "HID report", "GOP copy", "Frame gap",
                                 "Validate to copy", "Copy to retire"};
    static_assert(sizeof(names) / sizeof(names[0]) == Touch27StageCount, "one label per latency stage");
    memset(touchLatencyPanel.colors, 0, sizeof(touchLatencyPanel.colors));
    char heading[BP_COLS];
    snprintf(heading, sizeof(heading), "MUYU LATENCY (ms): samples / avg / P95 upper / max  page=%u", page);
    bp_line_bg(&touchLatencyPanel, 0, heading, 0xffffff, 0x202020);
    for (unsigned i = 0; i < Touch27StageCount; ++i) {
        const auto s = touchLatency[i].summary();
        char row[BP_COLS];
        if (s.count) snprintf(row, sizeof(row), "%s: %u / %u / %u / %u", names[i],
                              s.count, s.meanMs, s.p95LimitMs, s.maxMs);
        else snprintf(row, sizeof(row), "%s: no samples", names[i]);
        bp_line_bg(&touchLatencyPanel, i + 1, row, 0xffffff, 0x202020);
    }
    char swaps[BP_COLS];
    snprintf(swaps, sizeof(swaps), "SWAP timeouts=%llu fail/full=%u/%u miss copy/retire=%u/%u",
             static_cast<unsigned long long>(native_legacy_swap_timeouts - touchLatencyTimeoutBase),
             __atomic_load_n(&touchLatencyFailed, __ATOMIC_RELAXED), __atomic_load_n(&touchLatencyUntracked, __ATOMIC_RELAXED),
             __atomic_load_n(&touchLatencyUnmatched, __ATOMIC_RELAXED), __atomic_load_n(&touchLatencyRetireMiss, __ATOMIC_RELAXED));
    bp_line_bg(&touchLatencyPanel, Touch27StageCount + 1, swaps, 0xffffff, 0x202020);
    const unsigned statusLines[] = {2, 8};
    for (unsigned i = 0; i < sizeof(statusLines) / sizeof(statusLines[0]); ++i) {
        char row[BP_COLS];
        if (muyu_touch27_status(row, sizeof(row), statusLines[i]))
            bp_line_bg(&touchLatencyPanel, Touch27StageCount + 2 + i, row, 0xffffff, 0x202020);
    }
    char firstCopy[24];
    touchLatencyTime(firstCopy, sizeof(firstCopy), __atomic_load_n(&touchLatencyFirstCopy, __ATOMIC_RELAXED), start);
    snprintf(heading, sizeof(heading), "Arm to first copy: %s uncorrelated=%u full g/r=%u/%u", firstCopy,
             __atomic_load_n(&touchLatencyTrace.uncorrelated, __ATOMIC_RELAXED),
             __atomic_load_n(&touchLatencyTrace.gestureOverflow, __ATOMIC_RELAXED),
             __atomic_load_n(&touchLatencyTrace.requestOverflow, __ATOMIC_RELAXED));
    bp_line_bg(&touchLatencyPanel, 13, heading, 0xffffff, 0x202020);
    drawTouchLatencyTimeline(start, page);
    __asm__ volatile("dsb sy" ::: "memory");
}

static bp_display touchStatusPanel;
static IOWorkLoop *touchStatusLoop;
static unsigned touchStatusFrame;
static unsigned touchStatusTick;

// Both callers hold the display work-loop gate. A completed copy replaces
// these rows even if their text has not changed.
static void drawTouchStatus() {
    const unsigned frame = __atomic_load_n(&logoStatusFrames, __ATOMIC_ACQUIRE);
    if (!frame) return;
    if (frame != touchStatusFrame) {
        memset(touchStatusPanel.colors, 0, sizeof(touchStatusPanel.colors));
        touchStatusFrame = frame;
    }
    char row[BP_COLS];
    uint64_t ns;
    absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
    snprintf(row, sizeof(row), "TOUCH LIVE t=%us draw=%u frames=%u",
             unsigned(ns / 1000000000ULL), ++touchStatusTick, frame);
    bp_line_bg(&touchStatusPanel, 3, row, 0x00ffffff, 0x00202020);
    const bool started = muyu_touch27_status(row, sizeof(row), 7);
    bp_line_bg(&touchStatusPanel, 0, started ? row : "TOUCH DIAGNOSTICS waiting for driver", 0x00ffffff, 0x00202020);
    if (muyu_touch27_status(row, sizeof(row), 2))
        bp_line_bg(&touchStatusPanel, 1, row, 0x00ffffff, 0x00202020);
    if (muyu_touch27_status(row, sizeof(row), 8))
        bp_line_bg(&touchStatusPanel, 2, row, 0x00ffffff, 0x00202020);
    if (muyu_touch27_status(row, sizeof(row), 9))
        bp_line_bg(&touchStatusPanel, 4, row, 0x00ffffff, 0x00202020);
    __asm__ volatile("dsb sy" ::: "memory");
}

static void touchStatusWorker(void *arg, wait_result_t) {
    auto *display = static_cast<IOService *>(arg);
    auto *loop = __atomic_load_n(&touchStatusLoop, __ATOMIC_ACQUIRE);
    while (!display->isInactive()) {
        loop->runAction([](OSObject *owner, void *, void *, void *, void *) -> IOReturn {
            if (!static_cast<IOService *>(owner)->isInactive()) drawTouchStatus();
            return kIOReturnSuccess;
        }, display);
        IOSleep(2000);
    }
    thread_terminate_self();
}

static void logoStatusWorker(void *, wait_result_t) {
    static bp_display panel;
    if (!bindLogoStatusPanel(panel)) {
        thread_terminate_self();
        return;
    }
    // The kernel's exit records, kept when a snapshot lands on a writer.
    static MuyuExitView exits[8];
    static unsigned exitCount;
    unsigned previous = 0;
    unsigned quiet = 0;
    bool cleared = false;
    constexpr unsigned period = 3;
    for (unsigned tick = 0;; ++tick) {
        IOSleep(period * 1000);
        const unsigned frames = __atomic_load_n(&logoStatusFrames, __ATOMIC_ACQUIRE);
        if (frames != previous) {
            previous = frames;
            quiet = 0;
            // A new frame overwrote the overlay; discard the renderer's row cache.
            memset(panel.colors, 0, sizeof(panel.colors));
            continue;
        }
        quiet += period;
        if (quiet < (frames ? 20u : 30u)) continue;
        const unsigned elapsed = panelSeconds(mach_absolute_time());
        // Avoid drawing over active presentation. This is diagnostic only and never blocks a swap.
        if (__atomic_load_n(&logoStatusFrames, __ATOMIC_ACQUIRE) != frames) continue;
        if (frames) {
            if (quiet < 20) { drawStallNote(panel, frames, quiet, elapsed); continue; }
            // Black screen with cursor / stalled compositor: rotate stack pages so one boot
            // exposes the exact blocked WindowServer main thread without any userspace daemon.
            const unsigned dpage = (tick / 3) % 8;
            bp_clear(&panel);
            memset(panel.colors, 0, sizeof(panel.colors));
            drawDiagPage(panel, elapsed, dpage, frames);
            char frow[BP_COLS];
            snprintf(frow, sizeof frow, "STALL frames=%u transfers=%u swapOk=%u rej=%u reason=%u",
                     frames, unsigned(native_legacy_transfer_calls),
                     unsigned(native_legacy_swap_accepted_count), unsigned(native_legacy_swap_rejected_count),
                     unsigned(native_legacy_rej_reason));
            bp_line_bg(&panel, 41, frow, 0x00ffff00, 0x00202020);
        } else {
            // No first frame yet: the panel is the boot screen, and it follows the boot for an hour.
            if (elapsed > 3600) break;
            if (!cleared) {
                // The loader's last picture goes; from here the boot has one clean page.
                bp_clear(&panel);
                memset(panel.colors, 0, sizeof(panel.colors));
                panelBand(panel, 0, kPanelBand);
                cleared = true;
            }
            unsigned count = 0;
            if (muyu_exit_record_snapshot(exits, &count) == 0) exitCount = count;
            const int st = __atomic_load_n(&gDiagStatus, __ATOMIC_ACQUIRE);
            if (st > 0 && tick >= 3) {
                // Ready: deterministic slot rotation, each slot = 2 ticks (6 s): slot%slots == 0 -> status page,
                // otherwise diag page (slot%slots - 1). Starts straight on diag page 0 so stacks appear first.
                const unsigned slot = (tick - 3) / 2 + 1;
                const unsigned slots = __atomic_load_n(&gDiagPages, __ATOMIC_RELAXED) + 1;
                const unsigned which = slot % (slots ? slots : 2);
                if (which == 0) {
                    bp_clear(&panel);
                    drawBootPanel(panel, frames, elapsed, tick, exits, exitCount);
                } else {
                    drawDiagPage(panel, elapsed, which - 1, frames);
                }
            } else {
                drawBootPanel(panel, frames, elapsed, tick, exits, exitCount);
            }
        }
        __asm__ volatile("dsb sy" ::: "memory");
    }
    thread_terminate_self();
}

extern "C" unsigned muyu_touch27_display_frames(void) {
    // The displayTrace path still fills logoStatusFrames; independent of it,
    // the always-incremented transfer count is enough to release the touch
    // worker after a real frame. This avoids changing the transfer hot path.
    return native_legacy_transfer_calls ? native_legacy_transfer_calls : __atomic_load_n(&logoStatusFrames, __ATOMIC_ACQUIRE);
}

static void startLogoStatus() {
    unsigned enabled = 0;
    if (!displayTrace || !PE_parse_boot_argn("muyu-logo-status", &enabled, sizeof(enabled)) || enabled != 1) return;
    unsigned touch = 0;
    thread_t worker = nullptr;
    kern_return_t result;
    (void)PE_parse_boot_argn("muyu-touch-drv", &touch, sizeof(touch));
    // r35 diag: always run logoStatusWorker (boot status + kernel-captured WindowServer user stacks
    // rotation); it never overwrites active presentation once real frames land. touchStatusWorker
    // only draws 5 static rows and lacks the WindowServer stack pages we need now.
    (void)touch;
    (void)&touchStatusWorker;
    result = kernel_thread_start(logoStatusWorker, nullptr, &worker);
    if (result == KERN_SUCCESS) thread_deallocate(worker);
    else {
        IOLog("Muyu display: Logo status worker failed to start\n");
        return;
    }
    // The thread/state rows of the panel come from the snapshot worker (WindowServer, loginwindow by boot-ui-focus).
    thread_t diagThread = nullptr;
    if (kernel_thread_start(diagReaderWorker, nullptr, &diagThread) == KERN_SUCCESS) thread_deallocate(diagThread);
    if (kernel_thread_start(logoProcessWorker, nullptr, &worker) == KERN_SUCCESS) thread_deallocate(worker);
    else IOLog("Muyu display: Logo process worker failed to start\n");
}

// Lightweight touch bring-up readout that never covers the desktop:
// - draws nothing for the first 40 s (lets NVT touchWorker start and UI load);
// - draws only bottom 3 text rows (y ~1890..2016 on 2136p);
// - exits permanently and draws nothing further as soon as any touch HID report is delivered;
// - self-mutes at 600 s regardless. Reads only volatile counters, no locks, no file/oslog I/O.
static void touchMiniStatusWorker(void *, wait_result_t) {
    static bp_display panel;
    if (!bindLogoStatusPanel(panel)) thread_terminate_self();
    // Persistent compact bottom strip above the Dock (rows 42-44, y=1764..1890 on 2136p).
    // Never self-mutes on first HID report or elapsed time, and invalidates the row cache every pass so
    // WindowServer frame presents never leave stale/blacked-out cells behind.
    IOSleep(12000);
    for (;;) {
        memset(panel.colors, 0, sizeof(panel.colors));
        char row[BP_COLS];
        muyu_touch27_mini_nvt(row, sizeof(row));
        bp_line_bg(&panel, 42, row, 0x00ffff00, 0x00101010);
        snprintf(row, sizeof(row), "MS ent=%u bhr=%u hid=%u hr=%x seq=%u WSsw=%u",
                 (unsigned)__atomic_load_n(&native_touch_hid_enter, __ATOMIC_RELAXED),
                 (unsigned)__atomic_load_n(&native_touch_hid_bhr, __ATOMIC_RELAXED),
                 (unsigned)__atomic_load_n(&native_touch_hid_reports, __ATOMIC_RELAXED),
                 (unsigned)native_hid_input_results[6],
                 (unsigned)__atomic_load_n(&native_touch_seq, __ATOMIC_RELAXED),
                 (unsigned)__atomic_load_n(&native_legacy_swap_accepted_count, __ATOMIC_RELAXED));
        bp_line_bg(&panel, 43, row, 0x00ffffff, 0x00101010);
        snprintf(row, sizeof(row), "CUR x=%u y=%u btn=%u evdrv=%u hid=%u",
                 (unsigned)__atomic_load_n(&native_touch_mouse_x, __ATOMIC_RELAXED),
                 (unsigned)__atomic_load_n(&native_touch_mouse_y, __ATOMIC_RELAXED),
                 (unsigned)__atomic_load_n(&native_touch_mouse_btn, __ATOMIC_RELAXED),
                 (unsigned)__atomic_load_n(&native_hid_touch_evdrv, __ATOMIC_RELAXED),
                 (unsigned)__atomic_load_n(&native_touch_hid_reports, __ATOMIC_RELAXED));
        bp_line_bg(&panel, 44, row, 0x0000ffff, 0x00101010);
        __asm__ volatile("dsb sy" ::: "memory");
        IOSleep(2000);
    }
}

static void bootGuardClearWorker(void *, wait_result_t) {
    // The desktop is healthy once WindowServer has had a swap accepted; give it a few more seconds
    // for the first full frame, then zero the UEFI guard so the next boot counts from zero again.
    unsigned waited = 0;
    while (waited < 180000 && !__atomic_load_n(&native_legacy_swap_accepted_count, __ATOMIC_RELAXED)) {
        IOSleep(100);
        waited += 100;
    }
    if (!__atomic_load_n(&native_legacy_swap_accepted_count, __ATOMIC_RELAXED)) {
        IOLog("Muyu: boot-guard clear skipped: no accepted swap after %u ms\n", waited);
        thread_terminate_self();
    }
    IOSleep(5000);
    if (&native_ufs_boot_guard_clear) {
        const int rc = native_ufs_boot_guard_clear();
        IOLog("Muyu: boot-guard healthy clear rc=%d\n", rc);
    } else {
        IOLog("Muyu: boot-guard clear unavailable\n");
    }
    thread_terminate_self();
}

static void startBootGuardClear() {
    thread_t worker = nullptr;
    if (kernel_thread_start(bootGuardClearWorker, nullptr, &worker) == KERN_SUCCESS) thread_deallocate(worker);
    else IOLog("Muyu: boot-guard clear worker failed to start\n");
}

static void startTouchMiniStatus() {
    unsigned touchDrv = 0, miniHud = 0;
    if (!PE_parse_boot_argn("muyu-touch-mini-hud", &miniHud, sizeof(miniHud)) || miniHud != 1) return;
    if (!PE_parse_boot_argn("muyu-touch-drv", &touchDrv, sizeof(touchDrv)) || touchDrv != 1) return;
    thread_t worker = nullptr;
    if (kernel_thread_start(touchMiniStatusWorker, nullptr, &worker) == KERN_SUCCESS) thread_deallocate(worker);
}

void muyu_display_trace_family(int status) {
    unsigned enabled = 0;
    displayTrace = PE_parse_boot_argn("muyu-display-trace", &enabled, sizeof(enabled)) && enabled == 1;
    if (displayTrace) {
        muyu_set_display_method_trace(muyu_display_method_trace);
        printf("Muyu display: IOMobileGraphicsFamily load=%d\n", status);
    }
}

bool native_legacy_prepare_scanout(void) {
    native_legacy_prepare_calls=native_legacy_prepare_calls+1;
    // This defconfig has no boot progress renderer sharing the scanout buffer.
    if (displayTrace && !displayConsoleReleased && !displayTransferSucceeded) {
        printf("Muyu display: releasing text console for GOP transfer\n");
        PE_initialize_console(nullptr, kPEDisableScreen);
        displayConsoleReleased = true;
    }
    return true;
}
// Every exit of the display probes passes here. A probe that did not publish the display (stage 10) says where it stopped, once
// per exit: without the display the OS finds no framebuffer, and the stage is otherwise visible only in memory.
__attribute__((noinline)) void native_legacy_display_checkpoint(void) {
    __asm__ volatile("" ::: "memory");
    if(native_legacy_stage==10)return;
    IOLog("NativeLegacyDisplay: not published: stage %u meta %d init %u surface %d/%u probe %u start %u dt %u scale %d\n",
          native_legacy_stage,native_legacy_meta_status,native_legacy_init_result,native_legacy_surface_status,
          native_legacy_surface_found,native_legacy_probe_match,native_legacy_start_result,native_legacy_dt_attached,
          native_legacy_unit_scale_status);
}
__attribute__((noinline)) void native_legacy_gop_mapping_checkpoint(void) {__asm__ volatile("" ::: "memory");}
__attribute__((noinline)) void native_legacy_client_checkpoint(void) {__asm__ volatile("" ::: "memory");}
void native_legacy_pm_observed(unsigned stage,IOReturn status,unsigned long ordinal) {
    native_legacy_pm_stage=stage;native_legacy_pm_status=status;native_legacy_pm_ordinal=(uint32_t)ordinal;
    native_legacy_pm_calls=native_legacy_pm_calls+1;
    if(stage==3)native_legacy_pm_callbacks=native_legacy_pm_callbacks+1;
}
__attribute__((noinline)) void native_legacy_swap_validation_checkpoint(bool,unsigned,const void *,const void *) {__asm__ volatile("" ::: "memory");}
// Last rejected swap request, copied from the original request layout the validator reads (offsets
// qualified in NativeLegacyDisplay::validateSwap). Observation only; nothing here changes the verdict.
volatile uint64_t native_legacy_rej_surfaces[4];
volatile uint32_t native_legacy_rej_state[3],native_legacy_rej_options[3],native_legacy_rej_size[2],native_legacy_rej_rects[2][4];
char native_legacy_rej_class[32];
volatile uint64_t native_legacy_rej_surface[7];   // width, height, format, planes, stride, allocation, descriptor bytes of the last rejected surface
void native_legacy_surface_rejected(uint64_t width,uint64_t height,uint32_t format,uint32_t planes,uint64_t stride,uint64_t allocation,uint64_t bytes) {
    native_legacy_rej_surface[0]=width;native_legacy_rej_surface[1]=height;native_legacy_rej_surface[2]=format;native_legacy_rej_surface[3]=planes;
    native_legacy_rej_surface[4]=stride;native_legacy_rej_surface[5]=allocation;native_legacy_rej_surface[6]=bytes;
}
static void recordRejectedSwap(unsigned reason,const void *request,const void *surface) {
    const unsigned char *bytes=reinterpret_cast<const unsigned char *>(request);
    if(!bytes)return;
    native_legacy_rej_reason=reason;
    uint64_t surfaces[4]={};memcpy(surfaces,bytes+kRequestSurfaces,sizeof(surfaces));
    for(unsigned i=0;i<4;++i)native_legacy_rej_surfaces[i]=surfaces[i];
    for(unsigned i=0;i<3;++i){uint32_t a=0,b=0;memcpy(&a,bytes+kRequestMasks+4*i,4);memcpy(&b,bytes+kRequestOptions+4*i,4);
        native_legacy_rej_state[i]=a;native_legacy_rej_options[i]=b;}
    uint32_t w=0,h=0;memcpy(&w,bytes+kRequestDims,4);memcpy(&h,bytes+kRequestDims+4,4);native_legacy_rej_size[0]=w;native_legacy_rej_size[1]=h;
    const unsigned rectOffsets[2]={kRequestRect0,kRequestRect1};
    for(unsigned r=0;r<2;++r){uint32_t rect[4]={};memcpy(rect,bytes+rectOffsets[r],sizeof(rect));
        for(unsigned i=0;i<4;++i)native_legacy_rej_rects[r][i]=rect[i];}
    char name[32]={};
    if(surface){const OSObject *object=reinterpret_cast<const OSObject *>(surface);
        const OSMetaClass *meta=object->getMetaClass();const char *cls=meta?meta->getClassName():nullptr;
        if(cls)strlcpy(name,cls,sizeof(name));}
    memcpy(native_legacy_rej_class,name,sizeof(name));
}
// Content statistics of presented frames (copy = kind 0, blank fill = kind 1): the first 32 are kept, with the time
// in seconds since the first frame. A per-frame record shows the animation cadence and when the OS blanks the panel.
#define NATIVE_LEGACY_FRAMES 32
volatile uint32_t native_legacy_frame_count;
volatile uint32_t native_legacy_frame_kind[NATIVE_LEGACY_FRAMES];
volatile uint32_t native_legacy_frame_time[NATIVE_LEGACY_FRAMES];
volatile uint64_t native_legacy_frame_stats[NATIVE_LEGACY_FRAMES][5];
static uint64_t frameEpoch;
void native_legacy_frame_observed(unsigned kind,uint64_t count,uint64_t minx,uint64_t miny,uint64_t maxx,uint64_t maxy) {
    uint32_t n=native_legacy_frame_count;
    uint64_t now,frequency;
    __asm__ volatile("isb\n\tmrs %0, cntpct_el0":"=r"(now));__asm__ volatile("mrs %0, cntfrq_el0":"=r"(frequency));
    if(!frameEpoch)frameEpoch=now;
    if(n<NATIVE_LEGACY_FRAMES) {
        native_legacy_frame_kind[n]=kind;
        native_legacy_frame_time[n]=frequency?(uint32_t)((now-frameEpoch)/frequency):0;
        native_legacy_frame_stats[n][0]=count;native_legacy_frame_stats[n][1]=minx;native_legacy_frame_stats[n][2]=miny;
        native_legacy_frame_stats[n][3]=maxx;native_legacy_frame_stats[n][4]=maxy;
    }
    native_legacy_frame_count=n+1;
    if(n<NATIVE_LEGACY_FRAMES)
        printf("muyu-fb: frame %u kind %u: %llu lit pixels in (%llu,%llu)-(%llu,%llu)\n",n,kind,count,minx,miny,maxx,maxy);
}
volatile uint32_t native_legacy_frame_colors[8][4];
volatile uint64_t native_legacy_frame_color_counts[8][4],native_legacy_frame_color_other[8];
// Called right after the matching native_legacy_frame_observed(); fills slot count-1 (or the blank slot).
void native_legacy_frame_colors_observed(const uint32_t *colors,const uint64_t *counts,uint64_t other) {
    uint32_t n=native_legacy_frame_count;
    if(!n || n>8)return;   // dominant colours are kept for the first eight frames only
    n-=1;
    for(unsigned i=0;i<4;++i){native_legacy_frame_colors[n][i]=colors[i];native_legacy_frame_color_counts[n][i]=counts[i];}
    native_legacy_frame_color_other[n]=other;
}
// The life of every accepted swap, from the kernel's side: validated (the client submitted it), offered to the GPU copy (or started on the CPU),
// and retired. Times are microseconds since boot; the last 64 are kept.
struct SwapEvent {uint64_t submitted,offered,done;uint32_t number;};
static SwapEvent swapEvents[64];static uint32_t swapEventCount;
extern "C" void native_legacy_swap_stage(unsigned stage) {
    uint64_t nanoseconds;
    absolutetime_to_nanoseconds(mach_absolute_time(), &nanoseconds);
    const uint64_t now = nanoseconds / 1000;
    uint32_t total=swapEventCount;
    if(stage==0) {
        SwapEvent &e=swapEvents[total%64];e={now,0,0,total+1};swapEventCount=total+1;return;
    }
    uint32_t first=total>64?total-64:0;
    for(uint32_t i=first;i<total;++i) {
        SwapEvent &e=swapEvents[i%64];
        if(stage==1 && !e.offered && !e.done){e.offered=now;return;}
        if(stage==2 && !e.done){e.done=now;if(!e.offered)e.offered=now;return;}
    }
}
extern "C" unsigned native_legacy_swap_timeline(char *out,unsigned cap) {
    unsigned at=0;out[0]=0;
    uint32_t total=swapEventCount,first=total>40?total-40:0;
    for(uint32_t i=first;i<total && at+90<cap;++i) {
        const SwapEvent &e=swapEvents[i%64];
        uint64_t previous=i>first?swapEvents[(i-1)%64].submitted:e.submitted;
        at+=snprintf(out+at,cap-at,"W%u t=%llu.%03llus +%llums offer=%lldms done=%lldms\n",e.number,(unsigned long long)(e.submitted/1000000),
            (unsigned long long)((e.submitted/1000)%1000),(unsigned long long)((e.submitted-previous)/1000),
            e.offered?(long long)((e.offered-e.submitted)/1000):-1LL,e.done?(long long)((e.done-e.submitted)/1000):-1LL);
    }
    return at;
}
// The display refresh tick (NativeLegacyDisplay, vsync): vsync messages sent, arms, idle stops, late ticks, starts, refresh
// properties reported at that rate, and the rate.
static volatile uint64_t vsyncEvents[6];
static volatile unsigned vsyncHz;
// Each tick event while the diagnostic export holds a ring (BootDiagExport.c kernel.vsync.bin): (mach time << 3) | event, events as above
// (0 armed, 1 sent, 2 idle stop, 3 late, 4 started, 5 refresh reported). native_legacy_vsync_count counts every one.
extern "C" {uint64_t *native_legacy_vsync_ring;volatile uint32_t native_legacy_vsync_count;}
void native_legacy_vsync_observed(unsigned event,unsigned hz) {
    if(event<6)vsyncEvents[event]=vsyncEvents[event]+1;
    vsyncHz=hz;
    if(uint64_t *ring=native_legacy_vsync_ring) {
        const uint32_t n=__atomic_fetch_add(&native_legacy_vsync_count,1u,__ATOMIC_RELAXED);
        ring[n&65535]=(mach_absolute_time()<<3)|(event&7);
    }
}
extern "C" unsigned native_legacy_prepare_report(char *out,unsigned cap) {
    return (unsigned)snprintf(out,cap,"prepare calls=%u vsync hz=%u sent=%llu arms=%llu idle=%llu late=%llu start=%llu refresh=%llu",
        native_legacy_prepare_calls,vsyncHz,(unsigned long long)vsyncEvents[1],(unsigned long long)vsyncEvents[0],
        (unsigned long long)vsyncEvents[2],(unsigned long long)vsyncEvents[3],(unsigned long long)vsyncEvents[4],(unsigned long long)vsyncEvents[5]);
}


// Opt-in display presentation counters (muyu-fb-stat=1): direct-scanout path counters, accepted formats, CPU
// copies and the MDP VIG0/VIG1 source format registers. Diagnostic only; never touches a register.
extern "C" {
extern volatile uint32_t native_legacy_direct[14] __attribute__((weak_import));
extern volatile uint32_t native_legacy_formats[10] __attribute__((weak_import));
}
extern volatile uint64_t native_legacy_copy_n;
static volatile int muyuFbStatRunning;
static void muyuFbStatPrint(volatile uint32_t *mdp) {
    if (!&native_legacy_direct || !&native_legacy_formats) return;
    volatile uint32_t *v0 = mdp ? mdp + 0x4000 / 4 : nullptr;
    volatile uint32_t *v1 = mdp ? mdp + 0x6000 / 4 : nullptr;
    uint32_t f0 = v0 ? v0[0x30 / 4] : 0, u0 = v0 ? v0[0x34 / 4] : 0, o0 = v0 ? v0[0x38 / 4] : 0, s0 = v0 ? v0[0x24 / 4] : 0;
    uint32_t f1 = v1 ? v1[0x30 / 4] : 0, u1 = v1 ? v1[0x34 / 4] : 0, o1 = v1 ? v1[0x38 / 4] : 0, s1 = v1 ? v1[0x24 / 4] : 0;
    printf("muyu-fb-stat: direct flips=%u mapped=%u mapfail=%u slow=%u latchmax=%u latchsum=%u released=%u fallback=%u boot=%u held=%u waitsum=%u waitmax=%u w250=%u w8=%u fmt bgra=%u amp=%u half=%u ref=%u lastref=%08x dflip=%u gpu=%u hgpu=%u copy=%u hcopy=%u copies=%llu vig0 f=%08x u=%08x o=%08x st=%x src=%08x vig1 f=%08x u=%08x o=%08x st=%x src=%08x\n",
           native_legacy_direct[0], native_legacy_direct[1], native_legacy_direct[2], native_legacy_direct[3],
           native_legacy_direct[4], native_legacy_direct[5], native_legacy_direct[6], native_legacy_direct[7],
           native_legacy_direct[8], native_legacy_direct[9], native_legacy_direct[10], native_legacy_direct[11],
           native_legacy_direct[12], native_legacy_direct[13],
           native_legacy_formats[0], native_legacy_formats[1], native_legacy_formats[2], native_legacy_formats[3],
           native_legacy_formats[4], native_legacy_formats[5], native_legacy_formats[6], native_legacy_formats[7],
           native_legacy_formats[8], native_legacy_formats[9],
           (unsigned long long)native_legacy_copy_n, f0, u0, o0, s0, v0 ? v0[0x14 / 4] : 0, f1, u1, o1, s1, v1 ? v1[0x14 / 4] : 0);
}
static void muyuFbStatWorker(void *, wait_result_t) {
    IODeviceMemory *memory = IODeviceMemory::withRange(0xae01000ULL, 0x8f000);
    IOMemoryMap *map = memory ? memory->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
    if (memory) memory->release();
    volatile uint32_t *mdp = map ? reinterpret_cast<volatile uint32_t *>(static_cast<uintptr_t>(map->getVirtualAddress())) : nullptr;
    for (unsigned i = 0; i < 120 && __atomic_load_n(&muyuFbStatRunning, __ATOMIC_RELAXED); ++i) {
        muyuFbStatPrint(mdp);
        IOSleep(2000);
    }
    if (map) map->release();
    thread_terminate_self();
}
static void muyuFbStatStart(void) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("muyu-fb-stat", &enabled, sizeof(enabled)) || enabled != 1) return;
    __atomic_store_n(&muyuFbStatRunning, 1, __ATOMIC_RELAXED);
    thread_t worker = nullptr;
    if (kernel_thread_start(muyuFbStatWorker, nullptr, &worker) == KERN_SUCCESS) thread_deallocate(worker);
}

// The GOP configuration submits no GPU work; the DPU stage-1 window symbols (native_ufs_dpu_state/map)
// come from ShengUfs (drivers/ShengUfs/NativeUfs.cpp). The kernel linker requires definitions for the
// presenter's remaining weak imports.
extern "C" __attribute__((weak)) int native_gpu_trace_enabled(void) { return 0; }
extern "C" __attribute__((weak)) void native_gpu_trace_record(uint32_t, uint32_t, const uint64_t *, uint32_t) {}
extern "C" {
__attribute__((weak)) bool native_adreno_fences_detail(uint32_t *submitted, uint32_t *retired, uint32_t *) {
    *submitted = 0;
    *retired = 0;
    return true;
}
__attribute__((weak)) bool native_adreno_fences(uint32_t *submitted, uint32_t *retired) {
    return native_adreno_fences_detail(submitted, retired, nullptr);
}
}
void native_legacy_swap_validation_observed(bool accepted,unsigned reason,const void *request,const void *surface) {
    touchLatencyValidate(accepted, request);
    if(accepted)native_legacy_swap_stage(0);
    if(accepted)native_legacy_swap_accepted_count=native_legacy_swap_accepted_count+1;
    else {native_legacy_swap_rejected_count=native_legacy_swap_rejected_count+1;recordRejectedSwap(reason,request,surface);}
    native_legacy_swap_validation_calls=native_legacy_swap_validation_calls+1;
    native_legacy_swap_validation_result=accepted;native_legacy_swap_validation_reason=reason;
    native_legacy_swap_request=(uintptr_t)request;native_legacy_swap_surface=(uintptr_t)surface;
    if (displayTrace && native_legacy_swap_validation_calls <= 4) {
        printf("Muyu display: swap %u accepted=%u reason=%u\n",
            native_legacy_swap_validation_calls, unsigned(accepted), reason);
    }
    native_legacy_swap_validation_checkpoint(accepted,reason,request,surface);
}
// Time of the pixel copy into the scanout buffer (counter ticks): swaps completed, last/maximum/sum, for the banner.
volatile uint64_t native_legacy_copy_n,native_legacy_copy_last,native_legacy_copy_max,native_legacy_copy_sum,native_legacy_copy_bytes_last,native_legacy_copy_bytes_sum;
void native_legacy_copy_timing_observed(uint64_t ticks,uint64_t bytes) {
    native_legacy_copy_bytes_last=bytes;native_legacy_copy_bytes_sum=native_legacy_copy_bytes_sum+bytes;
    native_legacy_copy_n=native_legacy_copy_n+1;native_legacy_copy_last=ticks;native_legacy_copy_sum=native_legacy_copy_sum+ticks;
    if(ticks>native_legacy_copy_max)native_legacy_copy_max=ticks;
    if(native_legacy_copy_n<=32) {
        uint64_t frequency;__asm__ volatile("mrs %0, cntfrq_el0":"=r"(frequency));
        printf("muyu-fb: copy %u: %llu bytes in %llu us\n",(unsigned)native_legacy_copy_n,bytes,frequency?ticks*1000000/frequency:0);
    }
    // The pinned GOP backend does not issue this callback for a black fill.
    if (bytes && __atomic_load_n(&s0Enabled, __ATOMIC_ACQUIRE) && s0Loop->inGate()) s0CopyObserved = true;
}
__attribute__((noinline)) void native_legacy_transfer_observed(IOReturn status,const void *request,uint64_t bytes) {
    native_legacy_transfer_calls=native_legacy_transfer_calls+1;
    touchLatencyTransfer(status,request);
    if(status==kIOReturnSuccess) { native_legacy_swap_stage(2); native_legacy_mute_console(); touchLatencyPresent(); muyu_s0_cpu_present(); }
    native_legacy_transfer_status=status;native_legacy_transfer_request=(uintptr_t)request;native_legacy_transfer_bytes=bytes;
    if (displayTrace) {
        if (status == kIOReturnSuccess) {
            displayTransferSucceeded = true;
            __atomic_add_fetch(&logoStatusFrames, 1, __ATOMIC_RELEASE);
            auto *loop = __atomic_load_n(&touchStatusLoop, __ATOMIC_ACQUIRE);
            if (loop && loop->inGate()) drawTouchStatus();
        } else if (displayConsoleReleased && !displayTransferSucceeded) {
            // Preserve the diagnostic panel on failed transfers until the first successful swap.
            PE_initialize_console(nullptr, kPEEnableScreen);
            displayConsoleReleased = false;
        }
    }
    if (displayTrace && native_legacy_transfer_calls <= 4) {
        printf("Muyu display: transfer %u status=0x%x bytes=%llu\n",
            native_legacy_transfer_calls, unsigned(status), static_cast<unsigned long long>(bytes));
    }
}
bool native_legacy_gpu_offer(void *display,IOMemoryDescriptor *memory,uint64_t stride,uint32_t width,uint32_t height,uint32_t format) {
    return gpuHandoffPresenter && native_gop_gpu_offer(gpuHandoffPresenter,display,memory,stride,width,height,format);
}
void native_legacy_gpu_fallback_observed(int) {}
__attribute__((noinline)) void native_legacy_retirement_observed(IOService *display) {
    const unsigned char *bytes=reinterpret_cast<const unsigned char *>(display);
    uint64_t current=0,pending=0;
    memcpy(&current,bytes+kLegacyCurrentSwap,8);memcpy(&pending,bytes+kLegacyPendingHead,8);
    native_legacy_retired_current=current;native_legacy_retired_pending=pending;
    native_legacy_retirement_calls=native_legacy_retirement_calls+1;
}
// The display object's properties as they are now (the registration copy above predates setDisplayRefreshProperties and the rest): for the
// UFS log. Returns the bytes written (NUL-terminated).
extern "C" unsigned native_legacy_properties_now(char *out,unsigned cap) {
    if(!out || !cap)return 0;
    out[0]=0;
    IOService *display=reinterpret_cast<IOService *>(native_legacy_object);
    if(!display)return 0;
    OSSerialize *xml=OSSerialize::withCapacity(8192);
    unsigned size=0;
    if(xml && display->serializeProperties(xml)) {
        size=xml->getLength();if(size>=cap)size=cap-1;
        memcpy(out,xml->text(),size);out[size]=0;
    }
    OSSafeReleaseNULL(xml);
    return size;
}
void native_legacy_registration_observed(IOService *display) {
    native_legacy_registration_calls=native_legacy_registration_calls+1;
    OSSerialize *xml=OSSerialize::withCapacity(2048);
    if(xml && display->serializeProperties(xml)) {
        unsigned size=xml->getLength();if(size>=sizeof(native_legacy_properties))size=sizeof(native_legacy_properties)-1;
        memcpy(native_legacy_properties,xml->text(),size);native_legacy_properties[size]=0;native_legacy_properties_length=size;
    }
    OSSafeReleaseNULL(xml);
}
void native_legacy_client_enter(task_t task,uint32_t type) {
    native_legacy_client_calls=native_legacy_client_calls+1;native_legacy_client_task=(uintptr_t)task;
    native_legacy_client_type=type;native_legacy_client_pid=task?proc_pid((proc_t)get_bsdtask_info(task)):0;
}
void native_legacy_client_observed(IOReturn status,IOUserClient *client) {
    native_legacy_client_status=status;native_legacy_client_object=(uintptr_t)client;
    if(client)strlcpy(native_legacy_client_class,client->getMetaClass()->getClassName(),sizeof(native_legacy_client_class));
    if (displayTrace && native_legacy_client_calls <= 8) {
        printf("Muyu display: client pid=%d type=%u status=0x%x class=%s\n",
            native_legacy_client_pid, native_legacy_client_type, unsigned(status), client ? native_legacy_client_class : "-");
    }
    native_legacy_client_checkpoint();
}
__attribute__((noinline)) bool native_legacy_gop_mapping_observed(IOService *object,IOMemoryMap *mapping,uint32_t width,uint32_t height) {
    if((uintptr_t)object!=native_legacy_object)panic("NativeLegacyDisplay: wrong mapping owner");
    native_legacy_gop_map=(uintptr_t)mapping;native_legacy_gop_virtual=mapping->getVirtualAddress();
    native_legacy_gop_physical=mapping->getPhysicalAddress();native_legacy_gop_bytes=mapping->getLength();
    native_legacy_gop_width=width;native_legacy_gop_height=height;
    native_legacy_gop_mapping_checkpoint();
    unsigned enabled=0;PE_parse_boot_argn("offline-legacy-unit-scale",&enabled,sizeof(enabled));
    if(!enabled)return true;
    native_legacy_unit_scale_calls=native_legacy_unit_scale_calls+1;native_legacy_unit_scale_status=1;
    unsigned phase=0;PE_parse_boot_argn("offline-legacy-phase",&phase,sizeof(phase));
    PE_Video video={};
    // The value is the UI scale: logical points = actual scanout pixels / scale (1..3). It changes
    // only the published display-scale; the scanout copy still moves one actual pixel per pixel.
    if(enabled<1 || enabled>3 || phase!=4 || unitScaleChosen || PE_current_console(&video) ||
       video.v_width!=width || video.v_height!=height || video.v_rotate ||
       mapping->getPhysicalAddress()!=video.v_baseAddr)return false;
    // Explicit offline UI policy: `enabled` actual GOP scanout pixels per logical
    // point in each direction (1 = native pixels). This is not physical pixel density,
    // panel timing, an Apple device identity or a synthesized mode list.
    unitScaleChosen=IORegistryEntry::fromPath("/chosen",gIODTPlane);
    if(!unitScaleChosen || !publishOrMatchWord(unitScaleChosen,"display-scale",enabled,unitScaleAdded)) {
        finishUnitScalePolicy(false);return false;
    }
    // Uke alignment: honor the panel mounting angle the ADT already carries
    // (/chosen/display-rotation, 270 degrees from the Uke board) and fall back to
    // the upright GOP convention only when the property is absent.
    OSObject *rotationProperty=unitScaleChosen->getProperty("display-rotation");
    uint32_t actualRotation=0;
    if(rotationProperty) {
        OSData *rotation=OSDynamicCast(OSData,rotationProperty);
        if(!rotation || rotation->getLength()!=sizeof(actualRotation)) {
            finishUnitScalePolicy(false);return false;
        }
        memcpy(&actualRotation,rotation->getBytesNoCopy(),sizeof(actualRotation));
        if(actualRotation>=360 || actualRotation%90!=0) {
            finishUnitScalePolicy(false);return false;
        }
    } else if(!publishOrMatchWord(unitScaleChosen,"display-rotation",0,unitRotationAdded)) {
        finishUnitScalePolicy(false);return false;
    }
    native_legacy_chosen_scale=enabled;native_legacy_chosen_rotation=actualRotation;
    native_legacy_unit_scale_status=0;
    IOLog("Muyu: display mounting=%u deg scanout=%ux%u scale=%u\n",actualRotation,width,height,enabled);
    return true;
}
__attribute__((noreturn,noinline)) void native_legacy_backend_guard(unsigned slot,void *object,void *caller) {
    native_legacy_guard_slot=slot;native_legacy_guard_object=(uintptr_t)object;native_legacy_guard_caller=(uintptr_t)caller;
    panic("NativeLegacyDisplay: leaf=%u caller=%llx stage=%u PM=%u swap=%u/%u copy=%08x bytes=%llu retire=%u",
      slot,(uint64_t)(uintptr_t)caller,native_legacy_stage,native_legacy_pm_stage,
      native_legacy_swap_validation_result,native_legacy_swap_validation_reason,
      (unsigned)native_legacy_transfer_status,native_legacy_transfer_bytes,native_legacy_retirement_calls);
}
void native_legacy_display_probe(void);
void native_legacy_display_probe(void) {
    // The registration path and optional original-userclient inspection both
    // reach this boot-thread entry. Run class constructors only once; a second
    // postModLoad would attempt to register the same metaclasses again.
    if(native_legacy_stage)return;
    muyuFbStatStart();
    native_legacy_stage=1;void *handle=OSMetaClass::preModLoad(g_kernel_kmod_info.name);
    if(!handle){native_legacy_display_checkpoint();return;}
    native_legacy_display_static_init();native_gop_presenter_static_init();native_legacy_meta_status=OSMetaClass::postModLoad(handle);
    if(native_legacy_meta_status){native_legacy_display_checkpoint();return;}
    PE_Video video={};native_legacy_stage=2;
    if(PE_current_console(&video) || !video.v_baseAddr || !video.v_width || !video.v_height || video.v_depth!=32
        || video.v_rotate || video.v_width>16384 || video.v_height>16384 || video.v_rowBytes<video.v_width*4
        || video.v_rowBytes>UINT64_MAX/video.v_height){native_legacy_display_checkpoint();return;}
    IOService *display=native_legacy_display_allocate();native_legacy_object=(uintptr_t)display;
    if(!display){native_legacy_display_checkpoint();return;}
    native_legacy_object_size=display->getMetaClass()->getClassSize();
    native_legacy_parent_match=(display->metaCast("IOMobileFramebufferLegacy") && display->metaCast("IOMobileFramebuffer") && display->metaCast("IOService"));
    native_legacy_stage=3;native_legacy_init_result=display->init();
    unsigned phase=1;PE_parse_boot_argn("offline-legacy-phase",&phase,sizeof(phase));
    if(native_legacy_init_result && phase==4) {
        // IOSurface matches the real IOBSD resource, published by bsd_autoconf.
        // Retain this actual object until that normal lifecycle boundary.
        pendingLegacyDisplay=display;return;
    }
    native_legacy_stage=7;display->release();native_legacy_released=1;native_legacy_stage=8;
    native_legacy_display_checkpoint();
}
extern void boot_log_tick(unsigned) __attribute__((weak_import));
// uke's Adreno power probe (package/GpuPowerProbe.cpp): sheng-gpu-power=<1..9>.
// Weak, so a build without the GPU branch's object still links.
extern void sheng_gpu_power_probe(void) __attribute__((weak_import));
extern void muyu_thermal_probe(void) __attribute__((weak_import));
extern void sheng_cpufreq_probe(void) __attribute__((weak_import));
// Default framebuffer surface bring-up (offline-legacy-default-surface=1), from the accepted uke 27
// display path. The original Legacy class reads the platform enable byte at +0x1780 and, when set,
// creates a temporary surface at +0x1620 in slot 299. Only the absent platform driver ever installs
// the default surface at +0x1618, so adopt the created surface there and let the original slot
// 174/242 produce the IOSurfaceID and Mach port name. The region seed at +0x17c0 supplies the
// PurpleGfxMem allocation that the absent platform/GPU driver would otherwise provide; without it
// layout_buffers faults at 0xfffffff00578d110.
static void native_legacy_default_surface_state(IOService *display,unsigned mode) {
    const bool adopt=mode!=0;
    unsigned char *fb=reinterpret_cast<unsigned char *>(display);
    if(!fb)return;
    void *root=nullptr,*gate=nullptr,*workloop=nullptr,*surface=nullptr,*temp=nullptr,*region=nullptr;
    memcpy(&root,fb+0x1600,sizeof(root));
    memcpy(&gate,fb+0x1608,sizeof(gate));
    memcpy(&workloop,fb+0x1610,sizeof(workloop));
    memcpy(&surface,fb+0x1618,sizeof(surface));
    memcpy(&temp,fb+0x1620,sizeof(temp));
    memcpy(&region,fb+0x17c0,sizeof(region));
    uint32_t flag=fb[0x1780],width=0,height=0,format=0,planes=0,bpp=0,sid=0;
    memcpy(&width,fb+0x16b0,sizeof(width));
    memcpy(&height,fb+0x16b4,sizeof(height));
    memcpy(&format,fb+0x1700,sizeof(format));
    memcpy(&planes,fb+0x1704,sizeof(planes));
    memcpy(&bpp,fb+0x1708,sizeof(bpp));
    void *tempRegion=nullptr,*tempDescriptor=nullptr;
    if(temp) {
        memcpy(&sid,reinterpret_cast<unsigned char *>(temp)+0x10,sizeof(sid));
        memcpy(&tempRegion,reinterpret_cast<unsigned char *>(temp)+0x28,sizeof(tempRegion));
        memcpy(&tempDescriptor,reinterpret_cast<unsigned char *>(temp)+0x30,sizeof(tempDescriptor));
    }
    uint64_t tempDescriptorBytes=0,tempRegionBytes=0;
    if(tempDescriptor) tempDescriptorBytes=reinterpret_cast<IOMemoryDescriptor *>(tempDescriptor)->getLength();
    if(tempRegion) tempRegionBytes=reinterpret_cast<IOMemoryDescriptor *>(tempRegion)->getLength();
    // The adopted surface outlives the legacy display's stop: hold its memory descriptors so the
    // compositor's user mapping never points at freed pages (pmap_assert_free at the boot-log to UI
    // hand-off).
    if(tempRegion) reinterpret_cast<OSObject *>(tempRegion)->retain();
    if(tempDescriptor) reinterpret_cast<OSObject *>(tempDescriptor)->retain();
    IOLog("Muyu: display surface root=%p gate=%p wl=%p surface=%p temp=%p region=%p flag=%u dims=%ux%u mode=%08x/%u/%u sid=%u mem=%p desc=%p descbytes=%llu regionbytes=%llu debugger=%u\n",
        root,gate,workloop,surface,temp,region,(unsigned)flag,(unsigned)width,(unsigned)height,
        (unsigned)format,(unsigned)planes,(unsigned)bpp,(unsigned)sid,tempRegion,tempDescriptor,
        (unsigned long long)tempDescriptorBytes,(unsigned long long)tempRegionBytes,
        (unsigned)PE_i_can_has_debugger(NULL));
    uint32_t fields[16]={};
    if(temp) for(unsigned k=0;k<16;++k) memcpy(&fields[k],reinterpret_cast<unsigned char *>(temp)+0x60+4*k,4);
    PE_Video gop={};PE_current_console(&gop);
    IOLog("Muyu: surface fields +60 %08x %08x %08x %08x %08x %08x %08x %08x +80 %08x %08x %08x %08x %08x %08x %08x %08x gop=%ux%u rb=%u d=%u\n",
        fields[0],fields[1],fields[2],fields[3],fields[4],fields[5],fields[6],fields[7],
        fields[8],fields[9],fields[10],fields[11],fields[12],fields[13],fields[14],fields[15],
        (unsigned)gop.v_width,(unsigned)gop.v_height,(unsigned)gop.v_rowBytes,(unsigned)gop.v_depth);
    if(adopt && !surface && temp) {
        ((OSObject *)temp)->retain();
        memcpy(fb+0x1618,&temp,sizeof(temp));
        IOLog("Muyu: display surface adopted surface=%p sid=%u\n",temp,(unsigned)sid);
    }
    if(temp) {
        uint64_t allocation=0;
        memcpy(&allocation,reinterpret_cast<unsigned char *>(temp)+0x90,8);
        IOLog("Muyu: surface allocation %llu\n",(unsigned long long)allocation);
    }
    if(temp && region && mode==2 && tempDescriptor!=region) {
        OSObject *mapping=reinterpret_cast<OSObject *>(region);
        mapping->retain();
        memcpy(reinterpret_cast<unsigned char *>(temp)+0x30,&region,sizeof(region));
        IOLog("Muyu: surface mapping -> region %p bytes=%llu (mode 2)\n",region,
            (unsigned long long)reinterpret_cast<IOMemoryDescriptor *>(region)->getLength());
    }
}
// ported from the 17-line wiring: publish owned AppleKeyStore (sheng-aks)
extern void native_keystore_probe(void);
extern void uke_usb_probe(void) __attribute__((weak_import));
extern "C" void sheng_wifi_probe(void) __attribute__((weak_import));
extern "C" void sheng_adsp_probe(void) __attribute__((weak_import));

extern "C" void sheng_software_aes_probe(void);
extern "C" void sheng_ethernet_probe(void);
void native_legacy_display_late_probe(void);
void native_legacy_display_late_probe(void) {
    // First: AppleImage4's start already waits for an IOAESAccelerator, holding its expert lock (SoftwareAesProbe.cpp).
    sheng_software_aes_probe();
    // en0 IOEthernetController: IOTimeSyncClockManager derives its clockID from an interface MAC (ShengEthernet.cpp).
    sheng_ethernet_probe();
    unsigned defaultSurface=0;
    PE_parse_boot_argn("offline-legacy-default-surface",&defaultSurface,sizeof(defaultSurface));
    // Start the UFS diagnostic log writer (BootLog.c, sheng-log=1). The old board probe called this
    // directly; the 27-line probe must do the same or the SHLOG001 window at the end of userdata is
    // never written. Weak, so a build without BootLog.c still links.
    if (&boot_log_tick) boot_log_tick(0);
    native_keystore_probe();
    if (&uke_usb_probe) uke_usb_probe();
    // The WCN7850 worker starts before launchd and waits for the Data addon's firmware
    // directory (WifiProbe::findFirmware polls for up to 120 s), so it does not depend
    // on the display stage below.
    if (&sheng_wifi_probe) sheng_wifi_probe();
    // PMIC GLINK battery over ADSP (adsp=2 battery=1): the probe thread only runs when the boot args ask.
    if (&sheng_adsp_probe) sheng_adsp_probe();
    if (&sheng_gpu_power_probe) sheng_gpu_power_probe();
    if (&sheng_cpufreq_probe) sheng_cpufreq_probe();
    if (&muyu_thermal_probe) muyu_thermal_probe();
    uke_video_probe();
    if (!native_legacy_stage) return;
    IOService *display=pendingLegacyDisplay;if(!display){native_legacy_display_checkpoint();return;}pendingLegacyDisplay=nullptr;
    native_legacy_surface_status=OSKextLoadKextWithIdentifier("com.apple.iokit.IOSurface");
    // The IOSurface root service: iOS and iPadOS name it IOCoreSurfaceRoot; macOS leaves it unnamed, so its name is its class,
    // IOSurfaceRoot. IONameMatch takes either.
    OSDictionary *matching=OSDictionary::withCapacity(1);
    {
        const OSObject *names[]={OSString::withCString("IOCoreSurfaceRoot"),OSString::withCString("IOSurfaceRoot")};
        OSArray *list=names[0] && names[1]?OSArray::withObjects(names,2):nullptr;
        if(!matching || !list || !matching->setObject(gIONameMatchKey,list))OSSafeReleaseNULL(matching);
        OSSafeReleaseNULL(list);
        for(const OSObject *name:names)if(name)name->release();
    }
    IOService *surface=matching?IOService::waitForMatchingService(matching,5000000000ULL):nullptr;
    native_legacy_surface_found=surface!=nullptr;OSSafeReleaseNULL(surface);OSSafeReleaseNULL(matching);
    PE_Video video={};
    if(!native_legacy_surface_status && native_legacy_surface_found && !PE_current_console(&video)
        && video.v_baseAddr && video.v_width && video.v_height && video.v_depth==32
        && !video.v_rotate && video.v_width<=16384 && video.v_height<=16384
        && video.v_rowBytes>=video.v_width*4 && video.v_rowBytes<=UINT64_MAX/video.v_height) {
        native_legacy_video_base=video.v_baseAddr;native_legacy_video_bytes=video.v_rowBytes*video.v_height;
        // A real firmware framebuffer resource, with addresses and extent
        // obtained from the actual GOP handoff. It has no invented compatible,
        // display list, panel timing, GPU/fence completion or vendor registers.
        // A plain service: an IOPlatformDevice expects the platform expert as its provider (compareName calls it), not the resources.
        native_legacy_stage=4;IOService *nub=new IOService;
        native_legacy_nub=(uintptr_t)nub;bool nubAttached=false,nubStarted=false,attached=false,started=false;
        IORegistryEntry *displayTreeParent=nullptr;bool dtAttached=false;
        IOService *parent=IOService::getResourceService();
        IODeviceMemory *memory=IODeviceMemory::withRange(video.v_baseAddr,video.v_rowBytes*video.v_height);
        OSArray *ranges=OSArray::withCapacity(1);
        if(nub && memory && ranges && parent && nub->init()) {
            ranges->setObject(memory);nub->setDeviceMemory(ranges);nub->setName("NativeGOPFramebuffer");
            // Uke alignment (reference LegacyDisplayProbe.cpp:857-861): publish the board's
            // physical DPI from the ADT (/chosen/display-dot-pitch) through the generic GOP
            // provider; MobileGestalt and SpringBoard convert gesture distances in mm with it.
            {
                IORegistryEntry *chosen=IORegistryEntry::fromPath("/chosen",gIODTPlane);
                OSData *pitchData=chosen?OSDynamicCast(OSData,chosen->getProperty("display-dot-pitch")):nullptr;
                uint32_t pitch=0;
                if(pitchData && pitchData->getLength()==sizeof(pitch))memcpy(&pitch,pitchData->getBytesNoCopy(),sizeof(pitch));
                if(pitch>=50 && pitch<=1000 && nub->setProperty("dot-pitch",pitchData))
                    IOLog("Muyu: display physical pitch %u DPI from board ADT\n",pitch);
                OSSafeReleaseNULL(chosen);
            }
            nubAttached=nub->attach(parent);if(nubAttached)nubStarted=nub->start(parent);
            if(nubStarted) {
                // The original display family discovers its provider in the ADT plane.
                displayTreeParent=IORegistryEntry::fromPath("/arm-io",gIODTPlane);
                const char type[]="display-subsystem";OSData *data=OSData::withBytes(type,sizeof(type));
                if(displayTreeParent && data && nub->setProperty("device_type",data)) {
                    nub->setName("gop-display",gIODTPlane);dtAttached=nub->attachToParent(displayTreeParent,gIODTPlane);
                }
                OSSafeReleaseNULL(data);native_legacy_dt_attached=dtAttached;
                SInt32 score=0;native_legacy_probe_match=dtAttached && display->probe(nub,&score)==display;
                if(native_legacy_probe_match)attached=display->attach(nub);
                if(attached){
                    if(defaultSurface) {
                        unsigned char *fb=reinterpret_cast<unsigned char *>(display);
                        IOBufferMemoryDescriptor *region=
                            IOBufferMemoryDescriptor::withCapacity(0x2000000,kIODirectionOutIn);
                        uint32_t format=0x42475241,planes=1,bpp=4;
                        memset(fb+0x1700,0,0x70);
                        memcpy(fb+0x1700,&format,sizeof(format));
                        memcpy(fb+0x1704,&planes,sizeof(planes));
                        memcpy(fb+0x1708,&bpp,sizeof(bpp));
                        fb[0x1748]=0;
                        if(region) {
                            region->retain();
                            memcpy(fb+0x17c0,&region,sizeof(region));
                            fb[0x1780]|=1;
                            IOLog("Muyu: default surface region=%p bytes=%llu\n",
                                region,(unsigned long long)region->getLength());
                        } else {
                            IOLog("Muyu: default surface region allocation failed\n");
                        }
                    }
                    native_legacy_stage=5;started=display->start(nub);native_legacy_start_result=started;
                }
                if(started && defaultSurface)native_legacy_default_surface_state(display,defaultSurface);
                if(started) {
                    activeLegacyDisplay=display;activeGOPNub=nub;native_legacy_stage=10;
                    {
                        unsigned gpu=0;PE_parse_boot_argn("sheng-fb-gpu",&gpu,sizeof gpu);
                        if(gpu==1) {
                            // The original display code enumerates the display subsystem's children. The hand-off
                            // presenter must not be one of them: SpringBoard finds no display and crashes when the
                            // presenter is attached there (uke int-075/077). Attach it beside the resource service
                            // and point it at this nub only for the framebuffer memory.
                            IOService *handoff=native_gop_presenter_create();
                            IOService *home=IOService::getResourceService();
                            bool handoffAttached=false;
                            if(handoff && home)native_gop_presenter_set_source(handoff,nub);
                            if(handoff && home && handoff->init() && (handoffAttached=handoff->attach(home)) && handoff->start(home))gpuHandoffPresenter=handoff;
                            else {if(handoffAttached)handoff->detach(home);OSSafeReleaseNULL(handoff);}
                        }
                    }
                    finishUnitScalePolicy(true);
                    OSSafeReleaseNULL(ranges);OSSafeReleaseNULL(memory);OSSafeReleaseNULL(displayTreeParent);
                    IOLog("Muyu: iPadOS GOP framebuffer published (%llu x %llu, stride %llu)\n",
                          (unsigned long long)video.v_width,(unsigned long long)video.v_height,
                          (unsigned long long)video.v_rowBytes);
                    startLogoStatus();
                    startTouchMiniStatus();
                    startBootGuardClear();
                    startTouchLatency();
                    startS0Observation();
                    muyu_touch27_start();
                    sheng_backlight_probe();
                    muyu_buttons_probe();
                    if (&uke_sleep_probe) uke_sleep_probe();
                    return;
                }
            }
        }
        native_legacy_stage=6;finishUnitScalePolicy(false);
        if(started)display->stop(nub);if(attached)display->detach(nub);
        if(dtAttached)nub->detachFromParent(displayTreeParent,gIODTPlane);
        if(nubStarted)nub->stop(parent);if(nubAttached)nub->detach(parent);
        OSSafeReleaseNULL(ranges);OSSafeReleaseNULL(memory);OSSafeReleaseNULL(nub);
        OSSafeReleaseNULL(displayTreeParent);
    }
    native_legacy_stage=7;display->release();native_legacy_released=1;native_legacy_stage=8;
    native_legacy_display_checkpoint();
}
}
