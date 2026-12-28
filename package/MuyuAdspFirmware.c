// SPDX-License-Identifier: BSD-2-Clause-Patent
// Firmware files for the remote processors (they are never part of the build), read from the device's own split images
// NAME.b00, NAME.b01, ... in /image of its firmware partition (modem_a, else modem_b), a FAT volume read in place through
// the UFS driver (read only; nothing is installed and the boot image does not grow).
// Plain reads on the caller's thread: the ADSP thread is the only caller and it runs no interrupt work, so a slow read only
// delays that bring-up. The VFS fallback of the sheng original is dropped here: mixing BSD VFS headers with IOKit in this
// kernel tree's C compile record collides on libsa types, and the modem partition is the intended source on this board.
#include <IOKit/IOLib.h>
#include <sys/errno.h>
#include <string.h>
#include "FatVolume.h"
#include "QcomMdt.h"

extern int snprintf(char *str, size_t size, const char *format, ...);

int sheng_fw_open(const char *path, void **handle, uint64_t *size);
int sheng_fw_read(void *handle, uint64_t offset, void *to, size_t length);
void sheng_fw_close(void *handle);

extern int native_ufs_part_find(const char *name, uint32_t *lun, uint64_t *first, uint64_t *blocks) __attribute__((weak_import));
extern int native_ufs_part_read(uint32_t lun, uint64_t lba, uint32_t blocks, void *dst) __attribute__((weak_import));

// ---- the firmware partition ----
struct partition {
    uint32_t lun;
    uint64_t first;
    uint64_t cached;  // block in block (~0ULL: none)
    uint8_t block[4096];
};
static struct partition *gPart;
static FatVolume *gVolume;

// Bytes of the partition: whole blocks straight into to, the ends of a range through the one-block cache.
static int partitionRead(void *context, uint64_t offset, void *to, size_t length)
{
    struct partition *p = context;
    uint8_t *out = to;
    while (length) {
        const uint64_t lba = offset / 4096;
        const size_t within = (size_t)(offset % 4096);
        if (!within && length >= 4096) {
            const uint32_t n = length / 4096 > 256 ? 256 : (uint32_t)(length / 4096);
            if (!native_ufs_part_read(p->lun, p->first + lba, n, out)) return EIO;
            out += (size_t)n * 4096; offset += (uint64_t)n * 4096; length -= (size_t)n * 4096;
            continue;
        }
        if (p->cached != lba) {
            p->cached = ~0ULL;
            if (!native_ufs_part_read(p->lun, p->first + lba, 1, p->block)) return EIO;
            p->cached = lba;
        }
        const size_t take = 4096 - within < length ? 4096 - within : length;
        memcpy(out, p->block + within, take);
        out += take; offset += take; length -= take;
    }
    return 0;
}

static int mountPartition(void)
{
    static const char *const names[] = {"modem_a", "modem_b"};
    if (gVolume) return 0;
    if (!native_ufs_part_find || !native_ufs_part_read) return ENXIO;
    struct partition *p = IOMallocType(struct partition);
    FatVolume *v = IOMallocType(FatVolume);
    int rc = ENOENT;
    for (unsigned i = 0; i < 2 && rc; ++i) {
        uint64_t blocks = 0;
        // ENXIO while the UFS driver is not ready yet: the caller tries again later
        if (!native_ufs_part_find(names[i], &p->lun, &p->first, &blocks)) {rc = ENXIO; continue;}
        p->cached = ~0ULL;
        rc = fat_mount(v, blocks * 4096, partitionRead, p) ? EFTYPE : 0;
    }
    if (rc) {IOFreeType(p, struct partition); IOFreeType(v, FatVolume); return rc;}
    gPart = p;
    gVolume = v;
    return 0;
}

struct modem_image {
    QcomMdtSplit split;
    FatFile piece[QCOM_MDT_MAX_SEGMENTS];
};

static int pieceRead(void *context, unsigned piece, uint64_t offset, void *to, size_t length)
{
    struct modem_image *m = context;
    return fat_read(gVolume, &m->piece[piece], offset, to, length);
}

static int openModem(const char *name, struct modem_image **image, uint64_t *size)
{
    char path[48];
    int rc = mountPartition();
    if (rc) return rc;
    struct modem_image *m = IOMallocType(struct modem_image);
    snprintf(path, sizeof path, "image/%s.b00", name);
    FatFile headers;
    rc = fat_open(gVolume, path, &headers);
    if (rc == FatNotFound) rc = ENOENT;
    else if (rc) rc = EIO;
    else if (headers.size < 52 || headers.size > 64 * 1024) rc = EFTYPE;
    uint8_t *bytes = rc ? NULL : IOMallocData(headers.size);
    if (!rc && fat_read(gVolume, &headers, 0, bytes, headers.size)) rc = EIO;
    if (!rc && qcom_mdt_split(&m->split, bytes, headers.size)) rc = EFTYPE;
    if (bytes) IOFreeData(bytes, headers.size);
    for (unsigned i = 0; !rc && i < m->split.count; ++i) {
        if (!m->split.piece[i].size) continue;
        snprintf(path, sizeof path, "image/%s.b%02u", name, i);
        if (fat_open(gVolume, path, &m->piece[i])) rc = ENOENT;
        else if (m->piece[i].size < m->split.piece[i].size) rc = EFTYPE;
    }
    if (rc) {IOFreeType(m, struct modem_image); return rc;}
    *image = m;
    *size = m->split.size;
    return 0;
}

struct sheng_fw {
    struct modem_image *modem;
};

int sheng_fw_open(const char *path, void **handle, uint64_t *size)
{
    if (strncmp(path, "modem:", 6)) return ENOENT;
    struct sheng_fw *fw = IOMallocType(struct sheng_fw);
    if (!fw) return ENOMEM;
    fw->modem = NULL;
    const int error = openModem(path + 6, &fw->modem, size);
    if (error) {IOFreeType(fw, struct sheng_fw); return error;}
    *handle = fw;
    return 0;
}

int sheng_fw_read(void *handle, uint64_t offset, void *to, size_t length)
{
    struct sheng_fw *fw = handle;
    if (!fw || !fw->modem) return EIO;
    return qcom_mdt_split_read(&fw->modem->split, pieceRead, fw->modem, offset, to, length) ? EIO : 0;
}

void sheng_fw_close(void *handle)
{
    struct sheng_fw *fw = handle;
    if (!fw) return;
    if (fw->modem) IOFreeType(fw->modem, struct modem_image);
    IOFreeType(fw, struct sheng_fw);
}

// ---- macOS 27.3 link stubs ----------------------------------------------------------------
// The macOS XNU profile calls native_exit_trace (BootUiTraceProbe on sheng) and compiles
// WifiNet/WifiProbe with SHENG_WIFI_ETHERNET=1 (ShengEthernet on sheng). Until those two
// sheng-side drivers are ported to muyu, provide inert definitions so the kernel links and
// boots. The 4 sheng_ethernet_* placeholders are weak so ShengEthernet.cpp (ethernet=1) overrides them.
void native_exit_trace(int pid, const char *name, int status) { (void)pid; (void)name; (void)status; }
__attribute__((weak)) void *sheng_ethernet_ifnet(void) { return 0; }
__attribute__((weak)) int sheng_ethernet_wifi_attach(void *output, void *request, void *kernelRequest) {
    (void)output; (void)request; (void)kernelRequest; return 0;
}
__attribute__((weak)) void sheng_ethernet_wifi_link(int up) { (void)up; }
__attribute__((weak)) void sheng_ethernet_wifi_speed(unsigned long long bps) { (void)bps; }
void sheng_wifi_awdl_start(const unsigned char *mac) { (void)mac; }
// r50: WifiProbe.o, WifiNet.o, the mainline ath12k stack and MuyuAdspProbe.o are linked on macOS too
// (moved to the __UNIXNU_EXEC segments), so the native_wifi_* / nw_wifi_* / sheng_wifi_probe /
// sheng_adsp_probe placeholders that used to sit here are gone (nw_wifi_stats is defined by nw_wifi.o,
// nw_wifi_where by lx_rt.o). Keep only the definitions neither the linked objects nor ShengEthernet give:
//  - uke_video_probe: the Iris VPU stack stays out of the macOS kernel (only its Scm/RemoteProc helpers link).
void uke_video_probe(void) {}
