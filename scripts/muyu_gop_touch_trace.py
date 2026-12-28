# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Stage observation-only hooks on the reviewed 24A446 Muyu GOP backend."""
import hashlib
from pathlib import Path

GOP_REVISION = '2848d67262707487eabdfc2eca4a84da49348bd2'
# The CI --local-module checkout, not the older copy in the device repository.
GOP_SOURCE = Path('drivers/GopFramebuffer/NativeLegacyDisplay.cpp')
GOP_SOURCE_SHA256 = 'd594395c434b50feb6b74eefa5dcf9fd4b21a0bc491f3094f7180e1c0e03ea7d'
STAGED_SOURCE_SHA256 = '07ceb43d8165fd32917f18002034c12eed65653fcdd9a6da1815146444c2a34e'
TOUCH_REQUEST_TRACE = 'uncorrelated-input-and-request-stages'
STAGED_SOURCE = Path('build/native-legacy-display/touch-trace/NativeLegacyDisplay.cpp')
STAGING_HELPER = Path('scripts/muyu_gop_touch_trace.py')
BEGIN_COPY = 'muyu_touch27_latency_copy_stage(request, false);'
END_COPY = 'muyu_touch27_latency_copy_stage(request, true);'
STORE_BARRIER = '__asm__ volatile("dsb sy" ::: "memory");'


def instrument_gop_source(source: bytes) -> bytes:
    if hashlib.sha256(source).hexdigest() != GOP_SOURCE_SHA256:
        raise ValueError(f'24A446 Muyu GOP touch tracing requires the exact reviewed GOP checkout {GOP_REVISION}')

    text = source.decode('utf-8')

    def replace(old, new):
        nonlocal text
        if text.count(old) != 1:
            raise ValueError(f'24A446 GOP touch trace anchor is missing or ambiguous: {old!r}')
        text = text.replace(old, new, 1)

    abi_header = '#include "OriginalLegacyFramebufferABI.h"\n'
    replace(abi_header, abi_header + '#include "Touch27Latency.h"\n')
    validate = '    bool validateSwap(const OriginalLegacySwapRequest *request) override {\n'
    replace(validate, validate + '        muyu_touch27_latency_validate_begin(request);\n')
    selected = ('        const OriginalLegacySwapRequest *request=pendingSwapRequest();\n'
                '        if(!request || !isValidated(request)){stat(4);return;}\n')
    replace(selected, selected + '        muyu_touch27_latency_selected(request);\n')

    blank = '            if(!native_legacy_fill_pixels(reinterpret_cast<volatile void *>(bootMapping->getVirtualAddress()),\n'
    replace(blank, f'            {BEGIN_COPY}\n' + blank)
    blank_done = f'            {STORE_BARRIER}\n            shadowValid=false;'
    replace(blank_done, f'            {STORE_BARRIER}\n            {END_COPY}\n            shadowValid=false;')

    half = '            if(!convertHalfRows(reinterpret_cast<volatile void *>(bootMapping->getVirtualAddress()),bootMapping->getLength(),video.v_rowBytes,\n'
    replace(half, f'            {BEGIN_COPY}\n' + half)

    # A differential attempt and its plain fallback are one request copy phase.
    regular = '        uint64_t stored=UINT64_MAX;\n'
    replace(regular, regular + '        bool touchCopyStarted=false;\n')
    diff = '            if(!diffOff && shadow && shadowBytes>=need)\n'
    replace(diff, diff.rstrip('\n') + f' {{\n                {BEGIN_COPY}\n                touchCopyStarted=true;\n')
    diff_done = '                    source->getLength(),sourceStride,width,height,shadow,shadowValid);\n'
    replace(diff_done, diff_done + '            }\n')
    plain = '        if(stored==UINT64_MAX) {\n            shadowValid=false;\n'
    replace(plain, plain + f'            if(!touchCopyStarted) {BEGIN_COPY}\n')
    # Keep the existing hardware-counter sample bounded by its original reads.
    for indent, byte_count in ((12, 'length'), (8, 'stored')):
        timing = f'native_legacy_copy_timing_observed(copyEnd-copyStart,{byte_count});}}\n'
        counter = '{uint64_t copyEnd;__asm__ volatile("isb\\n\\tmrs %0, cntpct_el0":"=r"(copyEnd));'
        original_end = f'{" " * indent}{STORE_BARRIER}\n{" " * indent}{counter}{timing}'
        replace(original_end, f'{" " * indent}{STORE_BARRIER}\n{" " * indent}{counter}\n'
                f'{" " * (indent + 4)}{END_COPY}\n{" " * (indent + 4)}{timing}')

    dequeued = '        if(!activateOnlyPendingSwap(request))return false;\n'
    replace(dequeued, dequeued + '        const uint64_t touchRetireId=muyu_touch27_latency_retiring(request);\n')
    complete = '\n        IOMobileFramebufferLegacy::completeCurrentSwap();\n'
    replace(complete, complete + '        muyu_touch27_latency_retire_end(touchRetireId);\n')

    # 2026-12-25: on-screen touch calibration overlay. The compositor presents through
    # DPU direct scanout (dpu-scanout=2) once the UI runs, so the overlay must be written
    # onto the scanned surface pages, and onto the GOP buffer on the fallback copy paths.
    replace('#include "Touch27Latency.h"\n',
            '#include "Touch27Latency.h"\n'
            'extern "C" void muyu_touch_hud_overlay(uintptr_t base, unsigned stride, unsigned w, unsigned h);\n'
            'static IOMemoryMap *g_hudSlotMap[4] = {nullptr, nullptr, nullptr, nullptr};\n'
            'static IOMemoryDescriptor *g_hudSlotMem[4] = {nullptr, nullptr, nullptr, nullptr};\n'
            'static unsigned g_hudScanStride = 0, g_hudScanW = 0, g_hudScanH = 0;\n')

    replace('    void flip(uint32_t iova,uint32_t stride) {\n'
            '        shownStride=stride;\n'
            '        const uint32_t pipes[]={panelLeftPipe,kVig[1]};\n',
            '    void flip(uint32_t iova,uint32_t stride) {\n'
            '        shownStride=stride;\n'
            '        {\n'
            '            uint32_t hudW=0,hudH=0;getDisplayDimensions(&hudW,&hudH);\n'
            '            for(unsigned k=0;k<kDirectSlots;++k)if(directSlots[k].iova==iova && directSlots[k].memory) {\n'
            '                if(g_hudSlotMem[k]!=directSlots[k].memory) {\n'
            '                    if(g_hudSlotMap[k]){g_hudSlotMap[k]->release();g_hudSlotMap[k]=nullptr;}\n'
            '                    g_hudSlotMem[k]=directSlots[k].memory;\n'
            '                    g_hudSlotMap[k]=directSlots[k].memory->map(kIOMapAnywhere);\n'
            '                }\n'
            '                if(g_hudSlotMap[k] && g_hudSlotMap[k]->getVirtualAddress() && g_hudSlotMap[k]->getLength()>=(uint64_t)stride*hudH) {\n'
            '                    muyu_touch_hud_overlay((uintptr_t)g_hudSlotMap[k]->getVirtualAddress(),stride,hudW,hudH);\n'
            '                    flush_dcache64((addr64_t)g_hudSlotMap[k]->getVirtualAddress(),(unsigned)((uint64_t)stride*hudH),false);\n'
            '                }\n'
            '                break;\n'
            '            }\n'
            '        }\n'
            '        const uint32_t pipes[]={panelLeftPipe,kVig[1]};\n')

    replace('        if(slot.surface) {\n'
            '            slot.memory->complete();OSSafeReleaseNULL(slot.memory);OSSafeReleaseNULL(slot.surface);\n',
            '        if(slot.surface) {\n'
            '            if(pick>=0 && pick<4 && g_hudSlotMap[pick]){g_hudSlotMap[pick]->release();g_hudSlotMap[pick]=nullptr;g_hudSlotMem[pick]=nullptr;}\n'
            '            slot.memory->complete();OSSafeReleaseNULL(slot.memory);OSSafeReleaseNULL(slot.surface);\n')

    replace('            __asm__ volatile("dsb sy" ::: "memory");\n'
            '            muyu_touch27_latency_copy_stage(request, true);\n'
            '            shadowValid=false;\n',
            '            __asm__ volatile("dsb sy" ::: "memory");\n'
            '            muyu_touch27_latency_copy_stage(request, true);\n'
            '            muyu_touch_hud_overlay((uintptr_t)bootMapping->getVirtualAddress(), blank.v_rowBytes, bw, bh);\n'
            '            shadowValid=false;\n')

    replace('        if(nativeFull && !gpuBypass && native_legacy_gpu_offer(this,memory,sourceStride,width,height,copyFormat)) {\n'
            '#if defined(NATIVE_LEGACY_EXTERNAL_DISPLAY)\n',
            '        if(nativeFull && !gpuBypass && native_legacy_gpu_offer(this,memory,sourceStride,width,height,copyFormat)) {\n'
            '            g_hudScanStride=uint32_t(video.v_rowBytes);g_hudScanW=width;g_hudScanH=height;\n'
            '#if defined(NATIVE_LEGACY_EXTERNAL_DISPLAY)\n')

    replace('            __asm__ volatile("dsb sy" ::: "memory");\n'
            '            {uint64_t copyEnd;__asm__ volatile("isb\\n\\tmrs %0, cntpct_el0":"=r"(copyEnd));\n',
            '            __asm__ volatile("dsb sy" ::: "memory");\n'
            '            muyu_touch_hud_overlay((uintptr_t)bootMapping->getVirtualAddress(), video.v_rowBytes, width, height);\n'
            '            {uint64_t copyEnd;__asm__ volatile("isb\\n\\tmrs %0, cntpct_el0":"=r"(copyEnd));\n')

    replace('        __asm__ volatile("dsb sy" ::: "memory");\n'
            '        {uint64_t copyEnd;__asm__ volatile("isb\\n\\tmrs %0, cntpct_el0":"=r"(copyEnd));\n',
            '        __asm__ volatile("dsb sy" ::: "memory");\n'
            '        muyu_touch_hud_overlay((uintptr_t)bootMapping->getVirtualAddress(), video.v_rowBytes, width, height);\n'
            '        {uint64_t copyEnd;__asm__ volatile("isb\\n\\tmrs %0, cntpct_el0":"=r"(copyEnd));\n')

    replace('            if(status==0)native_legacy_transfer_observed(kIOReturnSuccess,request,gpuLength);\n',
            '            if(status==0){native_legacy_transfer_observed(kIOReturnSuccess,request,gpuLength);\n'
            '                if(bootMapping)muyu_touch_hud_overlay((uintptr_t)bootMapping->getVirtualAddress(),g_hudScanStride,g_hudScanW,g_hudScanH);}\n')

    replace('        if(status==0) {\n'
            '            native_legacy_transfer_observed(kIOReturnSuccess,request,gpuLength);\n'
            '            finishTransfer(request,true,mach_absolute_time());return;\n'
            '        }\n',
            '        if(status==0) {\n'
            '            native_legacy_transfer_observed(kIOReturnSuccess,request,gpuLength);\n'
            '            if(bootMapping)muyu_touch_hud_overlay((uintptr_t)bootMapping->getVirtualAddress(),g_hudScanStride,g_hudScanW,g_hudScanH);\n'
            '            finishTransfer(request,true,mach_absolute_time());return;\n'
            '        }\n')

    return text.encode('utf-8')


def stage_gop_source(source: Path, build_root: Path) -> tuple[Path, str, str]:
    original = source.read_bytes()
    staged = instrument_gop_source(original)
    staged_hash = hashlib.sha256(staged).hexdigest()
    if staged_hash != STAGED_SOURCE_SHA256:
        raise ValueError('The staged GOP source differs from the reviewed observation patch')
    destination = Path(build_root) / STAGED_SOURCE
    destination.parent.mkdir(parents=True, exist_ok=True)
    destination.write_bytes(staged)
    return destination, GOP_SOURCE_SHA256, staged_hash
