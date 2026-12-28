// SPDX-License-Identifier: BSD-2-Clause-Patent
// NativeNovatekTouch: the production NT36532E touch driver for muyu.
//
// Until 2026-10-26 the working touch path was a kernel thread started from the display probe
// (package/TouchProbeMuyu.cpp, muyu-touch-drv=1). It works, but it owns no object: the mappings, the DMA
// buffer, the NVT chip state and the thread are all globals of a diagnostic file, stop() does not exist,
// and the bring-up sequence is only reachable from that probe. This file is the same sequence as a real
// IOService: start() maps and brings the part up, then spawns the pump thread; stop() asks the pump to
// leave; the object is attached to the platform expert and registered, so it appears in the IORegistry
// like any other driver on this board.
//
// Everything in here was proved on hardware between 2026-10-25 and 2026-10-26 (docs/TOUCH-PORT.md
// §27-§33): GCC vote + SE4 RCG, the four SPI pads to mux 1 (0x184), SE DMA behind an apps-SMMU bypass,
// GENI init at 400 kHz for the download and 19.2 MHz for frames, nvt_identify, the host firmware download
// (with the event-buffer map retry), nvt_start_scanning, and a 32-byte THP header poll that reads a whole
// frame only when the counter moves. Contacts go out through native_touch_publish(), the seqlock
// NativeHidInput reads; the digitizer collection must live on the *keyboard* HID service, never on a
// separate digitizer-only service (that one never dispatches: TOUCH-PORT §32).
//
// What this driver deliberately does not do yet: the pin interrupt (gpio54 armed but never fired, and it
// stopped the panel's frame counter - TOUCH-PORT §33), and the vendor o81 firmware (the public NT36532E
// image is embedded today; see .cache/firmware/novatek/PROVENANCE.md).
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOPlatformExpert.h>
#include <string.h>
#include <stdarg.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
extern "C" {
#include "GeniSpi.h"                          // GENI SPI host library (shared with the probe)
#include "NvtProtocol.h"                      // NT36532 host protocol, next door
#include "NvtTouchCore.h"                     // touchdown processing
#include "TouchBoardMuyu.h"                   // board constants (GCC/TLMM/QUP/GPIO)
#include "SmmuBypass.h"                       // apps-SMMU pass-through planning
#include "NativeNovatekTouch.h"
}

// GENI SPI master opcodes for the engine's own chip select (proved on the pad in TOUCH-PORT §18).
#define TM_SPI_CS_ASSERT 8u
#define TM_SPI_CS_DEASSERT 9u

extern "C" int vsnprintf(char *buf, size_t size, const char *fmt, va_list ap);
extern "C" void thread_terminate_self(void);
extern "C" void native_touch_publish(const struct nvt_contact *contacts, unsigned count);

// Firmware geometry / map / points-gate snapshot for the periodic pump stats.
static struct nvt_fw_info g_fwi;
static const char *g_mapName = "?";
static int g_usePoints = -1;
extern "C" int native_touch_sink_ready(void);
extern "C" {extern volatile uint32_t native_touch_hid_reports;}

// Live on-screen calibration HUD shared state (2026-12-25). Avoids multi-boot syslog round-trips:
// the HUD draws candidate crosshair + heatmap on the physical scanout and Vol+/Vol- switch modes live.
extern "C" {
volatile int g_muyu_cal_mode = 0;
volatile int g_muyu_cal_flipY = 1;
volatile int g_muyu_cal_cand_x = -1;
volatile int g_muyu_cal_cand_y = -1;
volatile int g_muyu_cal_peak = 0;
volatile int g_muyu_cal_pcol = -1;
volatile int g_muyu_cal_prow = -1;
volatile int g_muyu_cal_refs = 0;
volatile unsigned g_muyu_cal_seq = 0;
int16_t g_muyu_cal_mat[2400];
}

// Robustness (2026-12-26, from pad6max): firmware reload / health check / ESD recovery.
static volatile unsigned g_reloadReq = 0, g_aliveReq = 0;
// Opt-in robustness (muyu-touch-robust=1). Default off: the O81 firmware did not ask for the FW_STATUS write
// and the extra event-buffer reads, and on 2026-12-26 the default-on version made touch inaccurate.
static int g_robust = 0;
static volatile unsigned g_reloadCount = 0, g_esdCount = 0, g_healthFails = 0;
extern "C" void native_touch_request_reload(void) { __atomic_store_n(&g_reloadReq, 1u, __ATOMIC_RELEASE); }
extern "C" void native_touch_check_alive(void) { __atomic_store_n(&g_aliveReq, 1u, __ATOMIC_RELEASE); }
extern "C" void native_touch_robust_stats(unsigned *reloads, unsigned *esd, unsigned *health) {
    if (reloads) *reloads = __atomic_load_n(&g_reloadCount, __ATOMIC_RELAXED);
    if (esd) *esd = __atomic_load_n(&g_esdCount, __ATOMIC_RELAXED);
    if (health) *health = __atomic_load_n(&g_healthFails, __ATOMIC_RELAXED);
}

static int32_t g_calRefSum[2400];
static int32_t g_calRef[2400];
static int g_calRefCnt = 0;
static int g_calField[2400];

// Build canonical 40x60 delta (or spatial high-pass) for a mode. Layout 0: index r*60+c; layout 1: index c*40+r.
static int muyuCalField(int layout, bool highPass, const int16_t *m, int *field) {
    if (!highPass) {
        int peak = 0;
        for (int r = 0; r < 40; ++r) {
            for (int c = 0; c < 60; ++c) {
                const int idx = layout == 0 ? (r * 60 + c) : (c * 40 + r);
                int d = (int)m[idx] - g_calRef[idx];
                if (d < 0) d = 0;
                field[r * 60 + c] = d;
                if (d > peak) peak = d;
            }
        }
        return peak;
    }
    for (int r = 0; r < 40; ++r) {
        for (int c = 0; c < 60; ++c) {
            const int i = r * 60 + c;
            const int up = m[r > 0 ? i - 60 : i], down = m[r < 39 ? i + 60 : i];
            const int left = m[c > 0 ? i - 1 : i], right = m[c < 59 ? i + 1 : i];
            int v = 4 * (int)m[i] - (int)up - (int)down - (int)left - (int)right;
            if (v < 0) v = 0;
            field[i] = v;
        }
    }
    int peak = 0;
    for (int i = 0; i < 2400; ++i) if (field[i] > peak) peak = field[i];
    return peak;
}

// Local 7x9 weighted centroid around the strongest peak; requires >=2 active nodes above the floor
// (community contract: two sensor nodes above the noise floor for a new contact, rejecting single-node noise).
static bool muyuCalCentroid(const int *field, int peak, int minPeak, int *outCx, int *outCy, int *outPc, int *outPr) {
    int bestI = 0, bestV = 0;
    for (int i = 0; i < 2400; ++i) if (field[i] > bestV) { bestV = field[i]; bestI = i; }
    const int pr = bestI / 60, pc = bestI % 60;
    *outPc = pc; *outPr = pr;
    if (peak < minPeak || bestV <= 0) return false;
    const int floorW = peak / 2;
    int64_t sumW = 0, sumR = 0, sumC = 0;
    int nodes = 0;
    for (int r = pr - 3; r <= pr + 3; ++r) {
        if (r < 0 || r >= 40) continue;
        for (int c = pc - 4; c <= pc + 4; ++c) {
            if (c < 0 || c >= 60) continue;
            const int w = field[r * 60 + c] - floorW;
            if (w <= 0) continue;
            ++nodes;
            sumW += w; sumR += (int64_t)w * r; sumC += (int64_t)w * c;
        }
    }
    if (sumW <= 0 || nodes < 2) return false;
    // Node-center position on the 0..31999 / 0..21359 axis space (cell i center at (i+0.5)/N of axis).
    int cx = (int)((2 * sumC + sumW) * 32000 / (120 * sumW));
    int cyRaw = (int)((2 * sumR + sumW) * 21360 / (80 * sumW));
    if (cx < 0) cx = 0; if (cx > 31999) cx = 31999;
    if (cyRaw < 0) cyRaw = 0; if (cyRaw > 21359) cyRaw = 21359;
    // O81 firmware stores the 40 touch rows as two half-reversed blocks: rows 0..19 cover the
    // top half of the panel reversed, rows 20..39 the bottom half reversed (fixed points at
    // 25% and 75% height, seam at 50%). Device-verified 2026-12-25. Convert the linear row
    // position into the physical screen position.
    if (cyRaw < 10680) cyRaw = 10680 - cyRaw;
    else cyRaw = 32040 - cyRaw;
    if (cyRaw < 0) cyRaw = 0; if (cyRaw > 21359) cyRaw = 21359;
    *outCx = cx; *outCy = cyRaw;
    return true;
}

// Generated by scripts/gen-touch-firmware.py from .cache/firmware/novatek/; weak so a kernel built without
// a vendor image still links (the driver then reports "no firmware object" and leaves the part alone).
extern "C" {
#ifdef MUYU_TOUCH27
extern const uint8_t native_touch_firmware[];
extern const uint32_t native_touch_firmware_size;
#else
extern const uint8_t native_touch_firmware[] __attribute__((weak_import));
extern const uint32_t native_touch_firmware_size __attribute__((weak_import));
#endif
}

#define NVT_LOG(...) do {IOLog("NATIVE-NVT " __VA_ARGS__); IOLog("\n");} while (0)
#ifdef MUYU_TOUCH27
#include "Touch27Latency.h"
extern "C" void muyu_touch27_bus_status(int, const uint8_t *);
extern "C" void muyu_touch27_raw_frame(int);
extern "C" void muyu_touch27_poll(nvt_poll_result, unsigned, unsigned);
extern "C" void muyu_touch27_baseline(unsigned, bool, unsigned);
extern "C" void muyu_touch27_point_begin();
extern "C" void muyu_touch27_point_sample(int, unsigned);
#define TOUCH_STAGE(n, id) muyu_touch27_bus_status(n, id)
#define TOUCH_FRAME(ok) muyu_touch27_raw_frame(ok)
#define TOUCH_POLL(kind, counter, type) muyu_touch27_poll(kind, counter, type)
#define TOUCH_BASELINE(type, ready, samples) muyu_touch27_baseline(type, ready, samples)
#else
#define TOUCH_STAGE(n, id) ((void)0)
#define TOUCH_FRAME(ok) ((void)0)
#define TOUCH_POLL(kind, counter, type) ((void)0)
#define TOUCH_BASELINE(type, ready, samples) ((void)0)
#endif

namespace {

struct Region {IOMemoryMap *keep; uintptr_t va;};

bool mapRegion(uint64_t phys, uint64_t length, Region &region) {
    region.keep = nullptr;
    region.va = 0;
    IODeviceMemory *memory = IODeviceMemory::withRange(phys, length);
    if (!memory) return false;
    region.keep = memory->map(kIOMapAnywhere | kIOMapInhibitCache);
    memory->release();
    if (region.keep) region.va = static_cast<uintptr_t>(region.keep->getVirtualAddress());
    return region.va != 0;
}
uint32_t rd32(uintptr_t base, uint32_t reg) {return *reinterpret_cast<volatile uint32_t *>(base + reg);}
void wr32(uintptr_t base, uint32_t reg, uint32_t value) {
    *reinterpret_cast<volatile uint32_t *>(base + reg) = value;
    __asm__ volatile("dsb sy" ::: "memory");
}
uint32_t ioRd(void *ctx, uint32_t reg) {return rd32(reinterpret_cast<uintptr_t>(ctx), reg);}
void ioWr(void *ctx, uint32_t reg, uint32_t value) {wr32(reinterpret_cast<uintptr_t>(ctx), reg, value);}
void ioDelayUs(void *, unsigned us) {IODelay(us);}

constexpr size_t kDmaBytes = 64 * 1024;
constexpr uint64_t kAppsSmmuBase = 0x15000000ULL;   // DT apps-smmu@15000000
constexpr uint64_t kAppsSmmuSize = 0x100000ULL;
constexpr uint16_t kQupSmmuSid = 0xa3;              // DT qupv3_0_geni_se: iommus = <&apps_smmu 0xa3 0>

void cacheRange(void *p, size_t len, int op) {      // 0 clean, 1 clean+invalidate, 2 invalidate
    uint64_t ctr;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(ctr));
    const size_t line = 4u << ((ctr >> 16) & 15);
    uintptr_t at = reinterpret_cast<uintptr_t>(p) & ~(line - 1);
    const uintptr_t end = reinterpret_cast<uintptr_t>(p) + len;
    for (; at < end; at += line) {
        if (op == 0) __asm__ volatile("dc cvac, %0" :: "r"(at) : "memory");
        else if (op == 1) __asm__ volatile("dc civac, %0" :: "r"(at) : "memory");
        else __asm__ volatile("dc ivac, %0" :: "r"(at) : "memory");
    }
    __asm__ volatile("dsb sy" ::: "memory");
}
void dmaClean(void *, void *p, size_t len) {cacheRange(p, len, 0);}
void dmaCleanInval(void *, void *p, size_t len) {cacheRange(p, len, 1);}
void dmaInval(void *, void *p, size_t len) {cacheRange(p, len, 2);}
uint32_t smmuRd(void *ctx, unsigned off) {return rd32(reinterpret_cast<uintptr_t>(ctx), off);}
void smmuWr(void *ctx, unsigned off, uint32_t value) {wr32(reinterpret_cast<uintptr_t>(ctx), off, value);}

// The engine's own chip select: GENI clears CS_TOGGLE and leaves the protocol layer to drive it with the
// SPI_CS_ASSERT/SPI_CS_DEASSERT commands (same as spi-geni-qcom). Without it the slave never answers.
int csCommand(uintptr_t se, uint32_t opcode) {
    wr32(se, SE_GENI_M_IRQ_CLEAR, 0xffffffffu);
    wr32(se, SE_GENI_M_CMD0, opcode << GENI_M_OPCODE_SHIFT);
    for (unsigned poll = 0; poll < 2000; ++poll) {
        const uint32_t status = rd32(se, SE_GENI_M_IRQ_STATUS);
        if (status & GENI_M_CMD_DONE) {wr32(se, SE_GENI_M_IRQ_CLEAR, status); return 0;}
        IODelay(10);
    }
    return -1;
}

// One host transfer with the engine's chip select held for its whole length (the vendor's SPI messages).
struct CsBus {uintptr_t se; struct geni_spi *spi;};
int csBusXfer(void *ctx, const uint8_t *out, uint8_t *in, size_t len) {
    CsBus *bus = static_cast<CsBus *>(ctx);
    if (csCommand(bus->se, TM_SPI_CS_ASSERT)) return -1;
    const int rc = geni_spi_transfer(bus->spi, out, in, len, 1);
    const int release = csCommand(bus->se, TM_SPI_CS_DEASSERT);
    return (rc || release) ? -1 : 0;
}
void busDelayMs(void *, unsigned ms) {IOSleep(ms);}

}  // namespace

class NativeNovatekTouch : public IOService {
    OSDeclareDefaultStructors(NativeNovatekTouch)
public:
    bool start(IOService *provider) override;
    void stop(IOService *provider) override;
    void free() override;

    // The pump thread: never returns until stop() asks it to.
    static void pumpEntry(void *self, wait_result_t);
    static NativeNovatekTouch *create();

private:
    bool clockOn();
    bool setPads();
    bool armDma();
    bool openBus();
    bool bringUp();
    bool downloadAndStart();
    bool reloadFirmware();
    void pump();
#ifdef MUYU_TOUCH27
    void pumpPoints();
    bool usePoints = false;
#endif

    Region gccMapped{}, tlmmMapped{}, qupMapped{}, smmuMapped{};
    uintptr_t se = 0, wrapper = 0;
    IOBufferMemoryDescriptor *dmaMemory = nullptr;
    uint8_t *dmaVirt = nullptr;
    uint64_t dmaPhys = 0;

    struct geni_spi spi{};
    struct nvt_bus bus{};
    struct nvt_chip chip{};
    struct nvt_touch_core *core = nullptr;
    CsBus csb{};
    uint8_t *tx = nullptr;
    uint8_t *rx = nullptr;

    bool quit = false;
    thread_t pumpThread = nullptr;
    bool pumpRunning = false;
    bool dmaPrepared = false;
};

OSDefineMetaClassAndStructors(NativeNovatekTouch, IOService)

bool NativeNovatekTouch::clockOn() {
    if (!gccMapped.va) return false;
    wr32(gccMapped.va, 0x52008, rd32(gccMapped.va, 0x52008) | TM_VOTE_WRAP0_S4);
    for (unsigned poll = 0; poll < 500 && (rd32(gccMapped.va, TM_GCC_HALT_S4) & TM_CBCR_CLK_OFF); ++poll) IODelay(10);
    if (rd32(gccMapped.va, TM_S4_RCG_CMD) & TM_CMD_RCG_ROOT_OFF) {
        wr32(gccMapped.va, TM_S4_RCG_CFG, 0);          // source TCXO, divider 1, mode 0
        wr32(gccMapped.va, TM_S4_RCG_M, 0);
        wr32(gccMapped.va, TM_S4_RCG_N, 0);
        wr32(gccMapped.va, TM_S4_RCG_CMD, rd32(gccMapped.va, TM_S4_RCG_CMD) | TM_CMD_RCG_ROOT_EN | TM_CMD_RCG_UPDATE);
        for (unsigned poll = 0; poll < 500; ++poll) {
            if (!(rd32(gccMapped.va, TM_S4_RCG_CMD) & TM_CMD_RCG_ROOT_OFF)) break;
            IODelay(10);
        }
    }
    return !(rd32(gccMapped.va, TM_GCC_HALT_S4) & TM_CBCR_CLK_OFF);
}

bool NativeNovatekTouch::setPads() {
    if (!tlmmMapped.va) return false;
    const unsigned pads[4] = {TM_GPIO_MISO, TM_GPIO_MOSI, TM_GPIO_CLK, TM_GPIO_CS};
    for (unsigned i = 0; i < 4; ++i) wr32(tlmmMapped.va, tm_tlmm_ctl_reg(pads[i]), TM_PIN_SPI_CTL);
    return true;
}

bool NativeNovatekTouch::armDma() {
    dmaMemory = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task,
        static_cast<IOOptionBits>(kIODirectionInOut) | static_cast<IOOptionBits>(kIOMemoryPhysicallyContiguous),
        2 * kDmaBytes, 0xfffffff000ULL);
    if (!dmaMemory || dmaMemory->prepare() != kIOReturnSuccess) {NVT_LOG("dma memory failed"); return false;}
    dmaPrepared = true;
    addr64_t segment = 0;
    dmaPhys = dmaMemory->getPhysicalSegment(0, &segment);
    dmaVirt = static_cast<uint8_t *>(dmaMemory->getBytesNoCopy());
    if (!dmaVirt || !dmaPhys || segment < 2 * kDmaBytes) {NVT_LOG("dma memory unusable"); return false;}
    memset(dmaVirt, 0, 2 * kDmaBytes);
    cacheRange(dmaVirt, 2 * kDmaBytes, 1);
    if (!mapRegion(kAppsSmmuBase, kAppsSmmuSize, smmuMapped)) {NVT_LOG("apps-smmu map failed"); return false;}
    struct smmu_io io = {reinterpret_cast<void *>(smmuMapped.va), smmuRd, smmuWr};
    const struct smmu_plan plan = smmu_plan_bypass(&io, kQupSmmuSid, dmaPhys, 2 * kDmaBytes);
    if (const char *error = smmu_configure_bypass(&io, &plan, kQupSmmuSid)) {
        NVT_LOG("DMA stream setup: %s", error);
        return false;
    }
    // The engine reads and writes through this buffer; the two halves are its TX and RX windows.
    spi.use_dma = 1;
    spi.dma.ctx = nullptr;
    spi.dma.clean = dmaClean;
    spi.dma.clean_inval = dmaCleanInval;
    spi.dma.inval = dmaInval;
    spi.dma.tx_virt = dmaVirt;
    spi.dma.rx_virt = dmaVirt + kDmaBytes;
    spi.dma.tx_phys = dmaPhys;
    spi.dma.rx_phys = dmaPhys + kDmaBytes;
    spi.dma.size = kDmaBytes;
    return plan.error == nullptr;
}

bool NativeNovatekTouch::openBus() {
    if (!clockOn()) {NVT_LOG("SE4 clock did not come up"); return false;}
    TOUCH_STAGE(4, nullptr);
    if (!setPads()) {NVT_LOG("TLMM pads unavailable"); return false;}
    TOUCH_STAGE(5, nullptr);
    spi.se.ctx = reinterpret_cast<void *>(se);
    spi.se.rd = ioRd;
    spi.se.wr = ioWr;
    spi.se.delay_us = ioDelayUs;
    spi.wrapper.ctx = reinterpret_cast<void *>(wrapper);
    spi.wrapper.rd = ioRd;
    spi.poll_limit = 200000;
    spi.poll_only = 2;
    spi.allow_fifo_disabled = 1;
    spi.use_dma = 0;
    if (!armDma()) return false;
    int rc = geni_spi_init(&spi);
    if (rc == 0) rc = geni_spi_set_clock(&spi, 400000, TM_SPI_HZ, 0);
    if (rc == 0) rc = geni_spi_setup(&spi, 0, 0);
    if (rc) {NVT_LOG("geni init/clock/setup rc=%d", rc); return false;}
    return true;
}

// Exactly the sequence stages 33-35 proved: id from ROM, then the host firmware download, then the three
// scan commands. The download's last handshake lives in the event buffer, and the ROM's ENB_CASC answer is
// not trustworthy, so a failed download is retried once with the other map.
bool NativeNovatekTouch::bringUp() {
    tx = static_cast<uint8_t *>(IOMalloc(NVT_TRANSFER_LEN + 8));
    rx = static_cast<uint8_t *>(IOMalloc(NVT_READ_MAX + 2));
    if (!tx || !rx) {NVT_LOG("bus buffers failed"); return false;}
    memset(&chip, 0, sizeof chip);
    memset(&bus, 0, sizeof bus);
    csb.se = se;
    csb.spi = &spi;
    bus.ctx = &csb;
    bus.xfer = csBusXfer;
    bus.delay_ms = busDelayMs;
    chip.bus = &bus;
    chip.scratch = tx;
    chip.rxbuf = rx;

    if (!openBus()) return false;
    TOUCH_STAGE(6, nullptr);
    const int idRc = nvt_identify(&chip);
    NVT_LOG("id rc=%d %02x%02x%02x%02x%02x%02x cascade=%d", idRc, chip.id[0], chip.id[1], chip.id[2], chip.id[3],
        chip.id[4], chip.id[5], chip.cascade);
    TOUCH_STAGE(idRc ? -6 : 7, chip.id);
    if (idRc) return false;

    if (!downloadAndStart()) { TOUCH_STAGE(-7, nullptr); return false; }
#ifdef MUYU_TOUCH27
    // O81 firmware point-table at 0x117700 is the sheng image's layout (yielded zero contacts on
    // 2026-12-25). Default to the matrix pump unless explicitly overridden.
    unsigned points = 0;
    PE_parse_boot_argn("muyu-touch-points", &points, sizeof points);
    // This address belongs to the pinned image, on the identified E map.
    constexpr uint8_t pointChip[] = {0x0e, 0x00, 0x04, 0x32, 0x65, 0x03};
    usePoints = points == 1 && !memcmp(chip.id, pointChip, sizeof pointChip) && chip.map->event_buf == 0x11c400 &&
        g_fwi.x_num == NVT_COLUMNS && g_fwi.y_num == NVT_ROWS &&
        g_fwi.abs_x_max == NVT_LONG_AXIS_MAX && g_fwi.abs_y_max == NVT_SHORT_AXIS_MAX;
    // Keep the firmware geometry, the selected map and the gate outcome visible
    // in every syslog capture via the periodic pump stats line.
    g_usePoints = usePoints ? 1 : 0;
    // Optional fixed calibration overrides for the final clean build (no kernel rebuild needed per test).
    unsigned calMode = 0, flipArg = 0;
    if (PE_parse_boot_argn("muyu-touch-cal-mode", &calMode, sizeof calMode) && calMode < 6)
        __atomic_store_n(&g_muyu_cal_mode, (int)calMode, __ATOMIC_RELEASE);
    if (PE_parse_boot_argn("muyu-touch-flip-y", &flipArg, sizeof flipArg) && flipArg <= 1)
        __atomic_store_n(&g_muyu_cal_flipY, (int)flipArg, __ATOMIC_RELEASE);
    NVT_LOG("points gate id=%02x%02x%02x%02x%02x%02x map=%s evt=%x geom=%u,%u %u,%u -> usePoints=%d",
        chip.id[0], chip.id[1], chip.id[2], chip.id[3], chip.id[4], chip.id[5],
        g_mapName, chip.map ? chip.map->event_buf : 0,
        g_fwi.x_num, g_fwi.y_num, g_fwi.abs_x_max, g_fwi.abs_y_max, g_usePoints);
#endif
    TOUCH_STAGE(8, nullptr);
    return true;
}

// Download the embedded NT36532E firmware, verify the post-boot handshake and start scanning.
// Separated from bringUp() so a panel reset / ESD event can reload it without re-identifying the part.
bool NativeNovatekTouch::downloadAndStart() {
#ifdef MUYU_TOUCH27
    const unsigned imageSize = native_touch_firmware_size;
#else
    const unsigned imageSize = &native_touch_firmware_size ? native_touch_firmware_size : 0;
    if (!&native_touch_firmware || !&native_touch_firmware_size || !imageSize) {
        NVT_LOG("no firmware object in this kernel (.cache/firmware/novatek/)");
        return false;
    }
#endif
    struct nvt_fw fw;
    memset(&fw, 0, sizeof fw);
    const int parseRc = nvt_fw_parse(&fw, native_touch_firmware, imageSize);
    if (parseRc || fw.count < 2) {NVT_LOG("firmware image rejected rc=%d parts=%u", parseRc, fw.count); return false;}
    for (unsigned pi = 0; pi < fw.count && pi < 8; ++pi)
        NVT_LOG("fw part[%u] %s bin=%x sram=%x size=%x crc=%x", pi, fw.part[pi].name,
            fw.part[pi].bin_addr, fw.part[pi].sram_addr, fw.part[pi].size, fw.part[pi].crc);
    chip.reset_retries = 60;                       // the vendor waits 10 polls of 10 ms; 60 tells slow from never
    int dl = nvt_download_firmware(&chip, &fw);
    NVT_LOG("download rc=%d stage=%u try=%u polls=%u", dl, chip.dl_stage, chip.dl_attempt, chip.dl_polls);
    if (dl) {
        nvt_use_map(&chip, 1, !chip.cascade);
        dl = nvt_download_firmware(&chip, &fw);
        NVT_LOG("download retry rc=%d stage=%u polls=%u", dl, chip.dl_stage, chip.dl_polls);
        if (dl) return false;
    }
    struct nvt_fw_info info;
    if (nvt_get_fw_info(&chip, &info)) {NVT_LOG("firmware info unreadable"); return false;}
    NVT_LOG("firmware v=%02x type=%02x nodes=%ux%u panel=%ux%u pid=%04x", info.fw_ver, info.fw_type,
        info.x_num, info.y_num, info.abs_x_max, info.abs_y_max, info.pid);
#ifdef MUYU_TOUCH27
    g_fwi = info;
    g_mapName = chip.map ? chip.map->name : "?";
#endif
    // Clear EVENT_FW_STATUS after boot (pad6max). Opt-in only: on O81 this write changed touch behaviour.
    if (g_robust) {
        const int fwStatus = nvt_clear_fw_status(&chip);
        if (fwStatus) NVT_LOG("fw status clear returned %d", fwStatus);
    }
    const int baseline = nvt_set_custom_cmd(&chip, 0x19, 0x0000);
    const int doze = nvt_set_doze_delay(&chip, 120);
    const int scan = nvt_set_custom_cmd(&chip, 0x01, 0x0002);
    if (baseline || scan) {NVT_LOG("scan command failed %d/%d", baseline, scan); return false;}
    if (doze) NVT_LOG("doze delay write returned %d", doze);
    return true;
}

bool NativeNovatekTouch::reloadFirmware() {
    native_touch_publish(nullptr, 0);
    IOSleep(60);
    const bool ok = downloadAndStart();
    if (ok) {
        nvt_touch_reset(core);
        g_calRefCnt = 0;
        memset(g_calRefSum, 0, sizeof g_calRefSum);
        g_muyu_cal_refs = 0;
        __atomic_add_fetch(&g_reloadCount, 1u, __ATOMIC_RELAXED);
    }
    return ok;
}

#ifdef MUYU_TOUCH27
void NativeNovatekTouch::pumpPoints() {
    uint8_t table[NVT_POINT_TABLE_BYTES];
    nvt_point points[NVT_POINT_SLOTS];
    nvt_contact contacts[NVT_POINT_SLOTS]{};
    unsigned failures = 0;
    bool down = false;
    TOUCH_STAGE(10, nullptr);
    while (!__atomic_load_n(&quit, __ATOMIC_ACQUIRE)) {
        muyu_touch27_point_begin();
        const int rc = nvt_read_points(&chip, table);
        unsigned invalid = 0;
        const int count = rc ? rc : nvt_decode_points(table, NVT_LONG_AXIS_MAX, NVT_SHORT_AXIS_MAX, points, &invalid);
        muyu_touch27_point_sample(count, invalid);
        if (count < 0) {
            if (down && ++failures >= 4) { native_touch_publish(nullptr, 0); down = false; }
        } else {
            failures = 0;
            {
                static int tracePts = -1, tracePtsLast = 0;
                if (tracePts < 0) { unsigned tv = 0; tracePts = (PE_parse_boot_argn("muyu-touch-trace", &tv, sizeof tv) && tv) ? 1 : 0; }
                if (tracePts && (count > 0) != (tracePtsLast > 0)) {
                    if (count > 0) NVT_LOG("pt down n=%d x=%d y=%d id=%d", count, points[0].x, points[0].y, points[0].id);
                    else NVT_LOG("pt up");
                }
                tracePtsLast = count;
            }
            for (int i = 0; i < count; ++i) {
                contacts[i].tracking_id = points[i].id;
                contacts[i].x = points[i].x;
                contacts[i].y = points[i].y;
            }
            if (count || down) native_touch_publish(count ? contacts : nullptr, static_cast<unsigned>(count));
            down = count != 0;
        }
        IOSleep(8);
    }
    if (down) native_touch_publish(nullptr, 0);
}
#endif

void NativeNovatekTouch::pump() {
#ifdef MUYU_TOUCH27
    if (usePoints) { pumpPoints(); return; }
#endif
    uint8_t *frame = static_cast<uint8_t *>(IOMalloc(NVT_THP_FRAME_LEN + 1));
    int16_t *matrix = static_cast<int16_t *>(IOMalloc(NVT_NODES * sizeof(int16_t)));
    if (!frame || !matrix) {
        if (frame) IOFree(frame, NVT_THP_FRAME_LEN + 1);
        if (matrix) IOFree(matrix, NVT_NODES * sizeof(int16_t));
        TOUCH_STAGE(-9, nullptr);
        return;
    }
    struct nvt_contact contacts[NVT_SLOTS];
    unsigned lastCounter = 0xffffffffu;
    unsigned frames = 0, contactsSeen = 0, published = 0, errors = 0, lastLog = 0, multi = 0;
    bool down = false;
    unsigned idleLoops = 0, healthTicks = 0, deadStreak = 0, loopTicks = 0;
    bool calDown = false;
    unsigned calMiss = 0;
    int lastPx = 16000, lastPy = 10680;
    struct nvt_contact lastPub[NVT_SLOTS];
    unsigned lastPubCount = 0;
    auto sameContacts = [&](const struct nvt_contact *c, unsigned n) {
        if (n != lastPubCount) return false;
        for (unsigned i = 0; i < n; ++i)
            if (c[i].x != lastPub[i].x || c[i].y != lastPub[i].y ||
                c[i].tracking_id != lastPub[i].tracking_id || c[i].slot != lastPub[i].slot) return false;
        return true;
    };
    auto publishIfChanged = [&](const struct nvt_contact *c, unsigned n) {
        if (sameContacts(c, n)) return;
        if (n) memcpy(lastPub, c, n * sizeof lastPub[0]);
        lastPubCount = n;
        native_touch_publish(n ? c : nullptr, n);
    };
    auto resetAfterReload = [&]() {
        down = false; calDown = false; calMiss = 0; lastPx = 16000; lastPy = 10680;
        lastPubCount = 0; lastCounter = 0xffffffffu; idleLoops = 0; healthTicks = 0; deadStreak = 0;
    };
#ifdef MUYU_TOUCH27
    uint64_t previousMatrix = 0;
#endif
    NVT_LOG("pumping at %u kHz", TM_SPI_HZ / 1000);
    TOUCH_STAGE(9, nullptr);
    while (!__atomic_load_n(&quit, __ATOMIC_ACQUIRE)) {
        // Robustness (pad6max): explicit reload request, periodic ESD signature and firmware health checks. Opt-in.
        if (g_robust && __atomic_exchange_n(&g_reloadReq, 0u, __ATOMIC_ACQ_REL)) {
            if (down) { native_touch_publish(nullptr, 0); down = false; }
            NVT_LOG("reload requested -> redownloading firmware");
            if (reloadFirmware()) resetAfterReload();
            else { deadStreak = 0; healthTicks = 0; }
            continue;
        }
        if (g_robust && __atomic_exchange_n(&g_aliveReq, 0u, __ATOMIC_ACQ_REL)) healthTicks = 250;
        if (g_robust && (++loopTicks & 63u) == 0u) {
            int esd = 0;
            if (!nvt_event_head_esd(&chip, &esd) && esd) {
                NVT_LOG("ESD 0x77 detected -> redownloading firmware");
                __atomic_add_fetch(&g_esdCount, 1u, __ATOMIC_RELAXED);
                if (reloadFirmware()) resetAfterReload();
                continue;
            }
        }
        if (g_robust && !down && ++healthTicks >= 250u) {
            healthTicks = 0;
            uint8_t fi[2] = {0, 0};
            const bool alive = !nvt_read(&chip, chip.map->event_buf + NVT_EVENT_FWINFO, fi, sizeof fi) &&
                               fi[0] != 0 && (uint8_t)(fi[0] + fi[1]) == 0xff;
            if (!alive) {
                if (++deadStreak >= 2u) {
                    NVT_LOG("fw health lost (%02x,%02x) -> redownloading firmware", fi[0], fi[1]);
                    __atomic_add_fetch(&g_healthFails, 1u, __ATOMIC_RELAXED);
                    if (reloadFirmware()) resetAfterReload();
                    continue;
                }
            } else {
                deadStreak = 0;
            }
        }
        ++idleLoops;
        uint8_t header[NVT_THP_PEEK_LEN];
        if (nvt_peek_frame_header(&chip, header)) {
            ++errors;
            TOUCH_FRAME(0);
            TOUCH_POLL(NVT_POLL_BUS, 0, 0);
            if (down) { native_touch_publish(nullptr, 0); down = false; }
            if (errors == 1) NVT_LOG("peek failed");
            IOSleep(10);
            continue;
        }
        if (!nvt_peek_valid(header)) {TOUCH_POLL(NVT_POLL_BAD_HEADER, 0, 0); IOSleep(2); continue;}
        const unsigned counter = nvt_peek_counter(header);
        const unsigned type = nvt_peek_type(header);
        const auto peekResult = nvt_matrix_header(counter, type, lastCounter);
        if (peekResult != NVT_POLL_MATRIX) {
            TOUCH_POLL(peekResult, counter, type); IOSleep(2); continue;
        }
#ifdef MUYU_TOUCH27
        const uint64_t readStart = muyu_touch27_latency_clock();
#endif
        const int readError = nvt_read_frame(&chip, frame);
#ifdef MUYU_TOUCH27
        const uint64_t readEnd = (readStart || previousMatrix) ? muyu_touch27_latency_now() : 0;
        if (readEnd) muyu_touch27_latency_sample(Touch27Read, readStart, readEnd);
#endif
        if (readError || !nvt_frame_header_valid(frame)) {
            ++errors; TOUCH_FRAME(0); TOUCH_POLL(NVT_POLL_BAD_READ, counter, type); IOSleep(2); continue;
        }
        // The controller may advance between the peek and the full read. Use
        // the full frame's type for the matrix, and deduplicate that frame ID.
        const unsigned readType = nvt_frame_type(frame), readCounter = nvt_frame_counter(frame);
        const auto readResult = nvt_matrix_header(readCounter, readType, lastCounter);
        if (readResult != NVT_POLL_MATRIX) {
            TOUCH_POLL(readResult, readCounter, readType); IOSleep(2); continue;
        }
        lastCounter = readCounter;
        TOUCH_POLL(NVT_POLL_MATRIX, readCounter, readType);
        TOUCH_FRAME(1);
        ++frames;
#ifdef MUYU_TOUCH27
        const uint64_t decodeStart = muyu_touch27_latency_clock();
        if (readEnd) {
            muyu_touch27_latency_sample(Touch27MatrixGap, previousMatrix, readEnd);
            previousMatrix = readStart ? readEnd : 0;
        }
#endif
        nvt_frame_matrix(frame, matrix);
        // Snapshot raw matrix for the on-screen heatmap (seqlock, readers spin on odd sequence).
        __atomic_store_n(&g_muyu_cal_seq, g_muyu_cal_seq + 1, __ATOMIC_RELAXED);
        __asm__ volatile("dmb ish" ::: "memory");
        memcpy(g_muyu_cal_mat, matrix, sizeof(g_muyu_cal_mat));
        __asm__ volatile("dmb ish" ::: "memory");
        __atomic_store_n(&g_muyu_cal_seq, g_muyu_cal_seq + 1, __ATOMIC_RELEASE);

        // Independent clean reference (72 startup frames; drifts ONLY when the field is untouched,
        // so a stationary finger is never absorbed into the reference like an idle-threshold detector would).
        if (g_calRefCnt < 72) {
            for (int i = 0; i < 2400; ++i) g_calRefSum[i] += matrix[i];
            ++g_calRefCnt;
            if (g_calRefCnt == 72)
                for (int i = 0; i < 2400; ++i) g_calRef[i] = g_calRefSum[i] / 72;
            g_muyu_cal_refs = g_calRefCnt;
        }

        const int calMode = __atomic_load_n(&g_muyu_cal_mode, __ATOMIC_RELAXED);
        int skipCalFrame = false;
        int layout = calMode == 2 ? 1 : 0;
        const bool highPass = calMode == 5;
        if (calMode == 3 && (readCounter & 1)) skipCalFrame = true;
        if (calMode == 4 && !(readCounter & 1)) skipCalFrame = true;
        if (calMode >= 3 && calMode <= 4) layout = 0;

        if (g_calRefCnt >= 72) {
            int p = muyuCalField(layout, highPass, matrix, g_calField);
            // Drift reference toward current frame only when untouched (peak below touch band).
            if (p < 140)
                for (int i = 0; i < 2400; ++i) {
                    int diff = (int)matrix[i] - g_calRef[i];
                    int step = diff / 32;
                    if (!step && diff) step = diff > 0 ? 1 : -1;
                    g_calRef[i] += step;
                }
        }
        if (skipCalFrame) { IOSleep(8); continue; }

        if (calMode == 0) {
            const int n = nvt_touch_process(core, matrix, readType, contacts, NVT_SLOTS);
#ifdef MUYU_TOUCH27
            if (decodeStart) muyu_touch27_latency_sample(Touch27Decode, decodeStart, muyu_touch27_latency_now());
#endif
            TOUCH_BASELINE(readType, core->have_reference != 0, core->startup_count);
            // Candidate preview for HUD green crosshair even in stock mode (layout 0 clean-ref).
            int cx = -1, cyRaw = -1, pc = -1, pr = -1, peak = 0;
            if (g_calRefCnt >= 72) {
                peak = muyuCalField(0, false, matrix, g_calField);
                muyuCalCentroid(g_calField, peak, 180, &cx, &cyRaw, &pc, &pr);
            }
            const int flipY = __atomic_load_n(&g_muyu_cal_flipY, __ATOMIC_RELAXED);
            g_muyu_cal_peak = peak; g_muyu_cal_pcol = pc; g_muyu_cal_prow = pr;
            g_muyu_cal_cand_x = cx;
            g_muyu_cal_cand_y = cx >= 0 ? (flipY ? (21359 - cyRaw) : cyRaw) : -1;

            if (n > 0) {
                ++contactsSeen;
                if (n > 1) ++multi;
                if (!sameContacts(contacts, static_cast<unsigned>(n))) {
                    publishIfChanged(contacts, static_cast<unsigned>(n));
                    ++published;
                }
                down = true;
            } else if (n == 0 && (down || native_touch_sink_ready())) {
                publishIfChanged(nullptr, 0);          // finger up
                down = false;
            }
        } else {
            int cx = -1, cyRaw = -1, pc = -1, pr = -1;
            const int peak = muyuCalField(layout, highPass, matrix, g_calField);
            const bool found = muyuCalCentroid(g_calField, peak, calDown ? 140 : 210, &cx, &cyRaw, &pc, &pr);
            const int flipY = __atomic_load_n(&g_muyu_cal_flipY, __ATOMIC_RELAXED);
            const int yScreen = flipY ? (21359 - cyRaw) : cyRaw;
            g_muyu_cal_peak = peak; g_muyu_cal_pcol = pc; g_muyu_cal_prow = pr;
            g_muyu_cal_cand_x = found ? cx : -1;
            g_muyu_cal_cand_y = found ? yScreen : -1;
            if (found) {
                // Adaptive smoothing: snap on touchdown, filter slow rests (no tap-as-drag jitter), follow fast swipes.
                if (!calDown) { lastPx = cx; lastPy = yScreen; }
                else {
                    const int dx = cx - lastPx, dy = yScreen - lastPy;
                    const int alpha = (dx * dx + dy * dy > 1200 * 1200) ? 75 : 40;
                    lastPx += dx * alpha / 100;
                    lastPy += dy * alpha / 100;
                }
                struct nvt_contact one = {};
                one.x = lastPx; one.y = 21359 - lastPy; one.tracking_id = 1; one.peak = peak;
                if (!sameContacts(&one, 1)) {
                    publishIfChanged(&one, 1);
                    ++published;
                }
                calDown = true; calMiss = 0;
                ++contactsSeen;
            } else if (calDown && ++calMiss <= 3) {
                struct nvt_contact one = {};
                one.x = lastPx; one.y = 21359 - lastPy; one.tracking_id = 1;
                publishIfChanged(&one, 1);
            } else if (calDown) {
                publishIfChanged(nullptr, 0);
                calDown = false;
            }
        }
        if (frames - lastLog >= 3000) {            // ~30 s at the measured ~100 fps
            lastLog = frames;
            NVT_LOG("frames=%u contacts=%u published=%u errors=%u hid=%u sink=%d multi=%u nodes=%u,%u panel=%u,%u map=%s points=%d reloads=%u esd=%u health=%u",
                frames, contactsSeen, published, errors, native_touch_hid_reports, native_touch_sink_ready(),
                multi, g_fwi.x_num, g_fwi.y_num, g_fwi.abs_x_max, g_fwi.abs_y_max, g_mapName, g_usePoints,
                __atomic_load_n(&g_reloadCount, __ATOMIC_RELAXED), __atomic_load_n(&g_esdCount, __ATOMIC_RELAXED),
                __atomic_load_n(&g_healthFails, __ATOMIC_RELAXED));
        }
    }
    if (down) publishIfChanged(nullptr, 0);
    IOFree(frame, NVT_THP_FRAME_LEN + 1);
    IOFree(matrix, NVT_NODES * sizeof(int16_t));
    NVT_LOG("pump stopped");
}

void NativeNovatekTouch::pumpEntry(void *self, wait_result_t) {
    NativeNovatekTouch *driver = static_cast<NativeNovatekTouch *>(self);
    if (driver) {
        driver->pump();
        __atomic_store_n(&driver->pumpRunning, false, __ATOMIC_RELEASE);
        driver->release();
    }
    thread_terminate_self();
}

bool NativeNovatekTouch::start(IOService *provider) {
    (void)provider;
    if (!mapRegion(TM_GCC_BASE, 0x200000, gccMapped) ||
        !mapRegion(TM_TLMM_BASE, 0x200000, tlmmMapped) ||
        !mapRegion(TM_QUP_WINDOW_BASE, TM_QUP_WINDOW_SIZE, qupMapped)) {
        NVT_LOG("register window mapping failed");
        return false;
    }
    se = qupMapped.va + TM_QUP_SE_OFFSET;
    wrapper = qupMapped.va + TM_QUP_WRAP_OFFSET;
    {
        unsigned robust = 0;
        if (PE_parse_boot_argn("muyu-touch-robust", &robust, sizeof robust) && robust) g_robust = 1;
    }
    core = static_cast<struct nvt_touch_core *>(IOMalloc(sizeof *core));
    if (!core) {NVT_LOG("touch core allocation failed"); return false;}
    nvt_touch_reset(core);

    // Give the display probe a few seconds to finish handing off the panel before the pump starts.
    // The old 45 s wait left touch offline long after the screen lit; muyu-touch-delay overrides (seconds, capped at 10 min).
    unsigned delay = 5;
    PE_parse_boot_argn("muyu-touch-delay", &delay, sizeof delay);
    if (delay > 600) delay = 600;
    if (delay) IOSleep(delay * 1000);
    if (__atomic_load_n(&quit, __ATOMIC_ACQUIRE)) return false;
    TOUCH_STAGE(3, nullptr);
    if (!bringUp()) {NVT_LOG("bring-up failed"); return false;}
    if (geni_spi_set_clock(&spi, TM_SPI_HZ, TM_SPI_HZ, 0)) {NVT_LOG("19.2 MHz clock failed"); return false;}

    retain();
    __atomic_store_n(&pumpRunning, true, __ATOMIC_RELEASE);
    if (kernel_thread_start(pumpEntry, this, &pumpThread) != KERN_SUCCESS) {
        __atomic_store_n(&pumpRunning, false, __ATOMIC_RELEASE);
        release();
        NVT_LOG("pump thread failed");
        return false;
    }
    registerService();
    NVT_LOG("started");
    return true;
}

void NativeNovatekTouch::stop(IOService *provider) {
    __atomic_store_n(&quit, true, __ATOMIC_RELEASE);
    if (pumpThread) {
        for (unsigned i = 0; i < 200 && __atomic_load_n(&pumpRunning, __ATOMIC_ACQUIRE); ++i) IOSleep(10);
        thread_deallocate(pumpThread);
        pumpThread = nullptr;
    }
    IOService::stop(provider);
}

void NativeNovatekTouch::free() {
    if (pumpThread) { thread_deallocate(pumpThread); pumpThread = nullptr; }
    if (core) {IOFree(core, sizeof *core); core = nullptr;}
    if (tx) {IOFree(tx, NVT_TRANSFER_LEN + 8); tx = nullptr;}
    if (rx) {IOFree(rx, NVT_READ_MAX + 2); rx = nullptr;}
    if (dmaMemory) {
        if (dmaPrepared) dmaMemory->complete();
        dmaMemory->release();
        dmaMemory = nullptr;
    }
    Region *regions[4] = {&gccMapped, &tlmmMapped, &qupMapped, &smmuMapped};
    for (unsigned i = 0; i < 4; ++i) {
        if (regions[i]->keep) {regions[i]->keep->release(); regions[i]->keep = nullptr; regions[i]->va = 0;}
    }
    IOService::free();
}

NativeNovatekTouch *NativeNovatekTouch::create() {
    NativeNovatekTouch *driver = new NativeNovatekTouch;
    if (!driver || !driver->init()) {
        if (driver) driver->release();
        return nullptr;
    }
    IOService *platform = static_cast<IOService *>(IOService::getPlatform());
    if (!platform || !driver->attach(platform) || !driver->start(platform)) {
        if (driver->getProvider()) driver->detach(platform);
        driver->release();
        return nullptr;
    }
    return driver;
}

extern "C" IOService *native_novatek_touch_start(void);
extern "C" IOService *native_novatek_touch_start(void) {
    unsigned enabled = 0;
    if (!PE_parse_boot_argn("muyu-touch-drv", &enabled, sizeof enabled) || !enabled) return nullptr;
    static IOService *service;
    if (service) return service;
    service = NativeNovatekTouch::create();
    NVT_LOG("driver object %s", service ? "started" : "not started");
    return service;
}
