// SPDX-License-Identifier: BSD-2-Clause-Patent
// Explicit offline keyboard/consumer input source. Uses the unchanged original
// HID parser and event dispatch; no user-client entitlement is substituted.
#include "OriginalHidDeviceABI.h"
#include "MuyuTouchNative.h"
#include <IOKit/IOLocks.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOWorkLoop.h>
#include <IOKit/IOCommandGate.h>
#include <IOKit/IOTimerEventSource.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOLib.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
extern "C" int boot_reset_probe(char *, unsigned) __attribute__((weak_import));
extern "C" int boot_reset_mark_bootloader(char *, unsigned) __attribute__((weak_import));
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSIterator.h>
#include <IOKit/IORegistryEntry.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <libkern/c++/OSData.h>
extern "C" void thread_terminate_self(void);
#if __has_feature(ptrauth_calls)
#include <ptrauth.h>
#endif
extern "C" void native_hid_input_observed(unsigned,int);
extern "C" void native_hid_live_checkpoint(IOService *);
extern "C" volatile uint32_t native_touch_native_stats[8] = {0};
extern "C" bool native_hid_input_requested(void);
extern "C" void native_touch_set_sink(void (*)(void *), void *) __attribute__((weak_import));
// Optional hardware buttons fed by the board button driver: a mask of report 2 bits, sent on every change.
extern "C" void native_buttons_set_sink(void (*)(void *, uint32_t), void *) __attribute__((weak_import));
// Optional touch digitizer fed by the board touch probe (kits/sheng/TouchProbe.cpp): finger set published with a seqlock.
extern "C" {
extern volatile uint32_t native_touch_seq, native_touch_count, native_touch_hid_reports;
volatile uint32_t native_hid_touch_evdrv;
volatile uint32_t native_touch_hid_enter;
volatile uint32_t native_touch_hid_bhr;
volatile uint32_t native_touch_mouse_x, native_touch_mouse_y, native_touch_mouse_btn;
extern volatile int native_touch_xs[12], native_touch_ys[12], native_touch_ids[12];
}
// Same container UUID as GopFramebuffer's containerID() and IOMFBUUID: WindowServer ties a digitizer to the
// built-in display by kUSBContainerID / displayUUID (WSHIDDisplayEventListener::handle_digitizer_added).
static void touchContainerUuid(char out[37]) {
    uint64_t seed=0;
    if(IORegistryEntry *chosen=IORegistryEntry::fromPath("/chosen",gIODTPlane)) {
        OSData *id=OSDynamicCast(OSData,chosen->getProperty("unique-chip-id"));
        if(id && id->getLength()>=sizeof(seed))memcpy(&seed,id->getBytesNoCopy(),sizeof(seed));
        chosen->release();
    }
    static const char label[]="builtin-display-container";
    uint64_t h=0xcbf29ce484222325ull;
    uint8_t u[16]={};
    for(unsigned i=0;i<8;++i)h=(h^((seed>>(8*i))&0xff))*0x100000001b3ull;
    for(unsigned half=0;half<2;++half) {
        for(const char *c=label;*c;++c)h=(h^(uint8_t)*c)*0x100000001b3ull;
        h=(h^half)*0x100000001b3ull;
        for(unsigned i=0;i<8;++i)u[half*8+i]=(uint8_t)(h>>(8*i));
    }
    u[6]=(uint8_t)((u[6]&0x0f)|0x50);u[8]=(uint8_t)((u[8]&0x3f)|0x80);
    snprintf(out,37,"%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
        (unsigned)u[0],(unsigned)u[1],(unsigned)u[2],(unsigned)u[3],(unsigned)u[4],(unsigned)u[5],
        (unsigned)u[6],(unsigned)u[7],(unsigned)u[8],(unsigned)u[9],(unsigned)u[10],(unsigned)u[11],
        (unsigned)u[12],(unsigned)u[13],(unsigned)u[14],(unsigned)u[15]);
}
// Keyboard Application collection ensures the original generic keyboard
// personality can match. Report 2 carries the Consumer buttons, bit 0 Menu (Home),
// bit 1 Power, bit 2 Volume Increment, bit 3 Volume Decrement. Report 1 is an
// ordinary boot keyboard report.
static const unsigned char descriptor[]={
    0x05,0x01,0x09,0x06,0xa1,0x01,0x85,0x01,
    0x05,0x07,0x19,0xe0,0x29,0xe7,0x15,0x00,0x25,0x01,
    0x75,0x01,0x95,0x08,0x81,0x02,
    0x75,0x08,0x95,0x01,0x81,0x03,
    0x19,0x00,0x29,0x65,0x15,0x00,0x25,0x65,
    0x75,0x08,0x95,0x06,0x81,0x00,
    0x85,0x02,0x05,0x0c,0x09,0x40,0x09,0x30,0x09,0xe9,0x09,0xea,0x15,0x00,0x25,0x01,
    0x75,0x01,0x95,0x04,0x81,0x02,
    0x75,0x04,0x95,0x01,0x81,0x03,0xc0
};
// Report 3: ten-finger Touch Screen collection (Tip Switch, Touch Valid, Contact Identifier, X, Y per finger, then Contact Count).
// Touch Valid (0x47) is the finger confidence: IOHIDEventDriver turns a finger transducer whose value is 0 into a hand (palm), which
// multi-finger and system edge gestures ignore, so every finger, down or lifting, sends 1.
// Coordinates are normalised to 0..32767 on both axes by the producer.
#define FINGER_DESC \
    0x09,0x22,0xa1,0x02, 0x09,0x42,0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x01,0x81,0x02, 0x09,0x47,0x81,0x02, 0x75,0x06,0x95,0x01,0x81,0x03, \
    0x09,0x51,0x75,0x08,0x95,0x01,0x15,0x00,0x26,0xff,0x00,0x81,0x02, \
    0x05,0x01,0x09,0x30,0x15,0x00,0x26,0xff,0x7f,0x75,0x10,0x95,0x01,0x81,0x02, 0x09,0x31,0x81,0x02, 0x05,0x0d, 0xc0,
static const unsigned char touchDescriptor[]={
    0x05,0x0d,0x09,0x04,0xa1,0x01,0x85,0x03,
    FINGER_DESC FINGER_DESC FINGER_DESC FINGER_DESC FINGER_DESC
    FINGER_DESC FINGER_DESC FINGER_DESC FINGER_DESC FINGER_DESC
    0x09,0x54,0x75,0x08,0x95,0x01,0x15,0x00,0x26,0xff,0x00,0x81,0x02,0xc0
};
// Absolute Pointer mouse (Report ID 2, 7 bytes), byte-for-byte from Opd2515TouchHid's proven macOS 27.3 kAbsMouseDescriptor.
static const unsigned char absMouseDescriptor[] = {
    0x05,0x01, 0x09,0x02, 0xa1,0x01, 0x85,0x02, 0x09,0x01, 0xa1,0x00,
    0x05,0x09, 0x19,0x01, 0x29,0x03, 0x15,0x00, 0x25,0x01, 0x95,0x03, 0x75,0x01, 0x81,0x02,
    0x95,0x01, 0x75,0x05, 0x81,0x03,
    0x05,0x01, 0x09,0x30, 0x15,0x00, 0x26,0x8f,0x06, 0x75,0x10, 0x95,0x01, 0x81,0x02,
    0x09,0x31, 0x15,0x00, 0x26,0xd7,0x09, 0x75,0x10, 0x95,0x01, 0x81,0x02,
    0x09,0x38, 0x15,0x81, 0x25,0x7f, 0x75,0x08, 0x95,0x01, 0x81,0x06,
    0xc0, 0xc0,
    // Second top-level collection: Consumer Control, Report ID 3, 3 bits + 5 pad = 2-byte report [3, mask].
    // mask bit0 (0x01)=Power(0x30), bit1 (0x02)=Volume Up(0xe9), bit2 (0x04)=Volume Down(0xea).
    // Mouse collection stays first (PrimaryUsagePage/Usage stays 0x01/0x02); handleReport routes Report ID 3
    // into IOHIDEventDriver's keyboard/consumer element handler on the same service.
    0x05,0x0c, 0x09,0x01, 0xa1,0x01, 0x85,0x03,
    0x09,0x30, 0x09,0xe9, 0x09,0xea, 0x15,0x00, 0x25,0x01,
    0x75,0x01, 0x95,0x03, 0x81,0x02,
    0x75,0x05, 0x95,0x01, 0x81,0x03,
    0xc0
};
#define TOUCH_FINGERS 10
// Edge contacts (int-163). A contact that starts within ~3 mm of a panel edge carries kIOHIDDigitizerEventFromEdgeTip (0x800) in its
// finger events' event mask for its whole life, as Apple's multitouch stack reports it (MultitouchHID). UIKit derives UITouch's edge
// type from that bit alone (_UIEventHIDTouchEdgeTypeForHIDEvent: 0x800/0x1000/0x2000/0x40000 -> 1..4), and every screen-edge
// recognizer of SpringBoard fails at once on edge type 0: int-162 logged edge=0 for touches starting 2 pt above the bottom edge and
// SBHomeGesturePanGestureRecognizer / SBFluidSwitcherScreenEdgePanGestureRecognizer going 0->5, so no home or switcher gesture.
// 24A446 (IOHIDFamily-2238.120.5) keeps IOHIDEventDriver/AppleUserHIDEventService in a 220-slot
// vtable whose entries and vptr are arm64e PAC-signed with per-slot diversities. A raw memcpy of
// that table (the old 343-line Muyu copy) is not a valid copy: the first dispatch fails PAC
// authentication. This copy re-signs every slot and the vptr; if any slot does not check out,
// the original table is left untouched.
namespace edge {
enum {kSlots=256,kDispatch=198,kGetType=18,kGetInteger=23,kSetInteger=24,kGetFixed=25,kContacts=256};
enum : uint32_t {kDigitizer=11,kX=0xB0000,kY=0xB0001,kIndex=0xB0005,kMask=0xB0007,kTouch=0xB0009,kMaskTouch=2,kFromEdgeTip=0x800};
// 48 panel pixels of Muyu's 3200 x 2136 panel, in the driver's normalised IOFixed coordinates.
static const int32_t kEdgeX=48*65536/3200,kEdgeY=48*65536/2136;
static bool fromEdge[kContacts];
extern "C" {volatile uint32_t native_touch_edge_stats[4];}   // [0] installed, [1] contacts begun, [2] of them at an edge, [3] skipped events
// [0] reports with two or more fingers down, [1] the most fingers down in one report, [2] tip-up entries sent for vanished fingers
extern "C" {volatile uint32_t native_touch_hid_multi[3];}
// [0] reports sent, [1] returns without an event driver, [2] no new sequence, [3] torn read
extern "C" {volatile uint32_t native_touch_send_stats[4];}
// [0] handleOpen calls, [1] handleStart calls, [2] entries into the wrapped dispatchEvent, [3] of those digitizer
// events. A digitizer that sends reports but never shows up in [2] was never parsed by its event driver.
extern "C" {volatile uint32_t native_hid_open_stats[4];}
// Which instance owns the sink (1 = keyboard service, 2 = split digitizer) and how many sends came from each:
// [0] from the keyboard service, [1] from the split digitizer.
extern "C" {volatile uint32_t native_hid_sink_device, native_hid_touch_which[2];}
#if __has_feature(ptrauth_calls)
using Dispatch=void (*)(IOService *,OSObject *,IOOptionBits);
static Dispatch originalDispatch;
enum : uint16_t {kDivDispatch=0x1134,kDivGetType=0x8758,kDivGetInteger=0x02c5,kDivSetInteger=0x130e,kDivGetFixed=0xf637,kVptrDiscriminator=0xcda1};
static void **vtableOf(void *object) {
    return reinterpret_cast<void **>(ptrauth_auth_data(*reinterpret_cast<void **>(object),ptrauth_key_process_independent_data,
        ptrauth_blend_discriminator(object,kVptrDiscriminator)));
}
template <typename R,typename... A> static R call(void *object,unsigned slot,uint16_t diversity,A... args) {
    void **entry=vtableOf(object)+slot;
    void *function=ptrauth_auth_and_resign(*entry,ptrauth_key_function_pointer,ptrauth_blend_discriminator(entry,diversity),
        ptrauth_key_function_pointer,0);
    return reinterpret_cast<R (*)(void *,A...)>(function)(object,args...);
}
#else
static uintptr_t originalDispatch;
template <typename R,typename... A> static R call(void *object,unsigned slot,uint16_t,A... args) {
    return reinterpret_cast<R (*)(void *,A...)>((*reinterpret_cast<uintptr_t **>(object))[slot])(object,args...);
}
enum : uint16_t {kDivDispatch=0,kDivGetType=0,kDivGetInteger=0,kDivSetInteger=0,kDivGetFixed=0,kVptrDiscriminator=0};
#endif
static void markEdgeTip(void *event,uint32_t mask) {
    call<void,uint32_t,int32_t,IOOptionBits>(event,kSetInteger,kDivSetInteger,kMask,(int32_t)(mask|kFromEdgeTip),0);
}
// One finger event; true when it now carries the bit.
static bool mark(void *child) {
    if(call<uint32_t,IOOptionBits>(child,kGetType,kDivGetType,0)!=kDigitizer)return false;   // the scan-time vendor child
    const uint32_t index=(uint32_t)call<int32_t,uint32_t,IOOptionBits>(child,kGetInteger,kDivGetInteger,kIndex,0);
    if(index>=kContacts) {native_touch_edge_stats[3]=native_touch_edge_stats[3]+1;return false;}
    const uint32_t mask=(uint32_t)call<int32_t,uint32_t,IOOptionBits>(child,kGetInteger,kDivGetInteger,kMask,0);
    const bool touch=call<int32_t,uint32_t,IOOptionBits>(child,kGetInteger,kDivGetInteger,kTouch,0)!=0;
    if((mask&kMaskTouch) && touch) {   // the contact begins: its position now decides
        const int32_t x=call<int32_t,uint32_t,IOOptionBits>(child,kGetFixed,kDivGetFixed,kX,0),y=call<int32_t,uint32_t,IOOptionBits>(child,kGetFixed,kDivGetFixed,kY,0);
        fromEdge[index]=x<kEdgeX || x>65536-kEdgeX || y<kEdgeY || y>65536-kEdgeY;
        native_touch_edge_stats[1]=native_touch_edge_stats[1]+1;
        if(fromEdge[index]) {
            native_touch_edge_stats[2]=native_touch_edge_stats[2]+1;
            static unsigned edgeLogged;
            if(edgeLogged<8) {edgeLogged++;IOLog("MUYU EDGE contact index=%u x=%d y=%d\n",index,x,y);}
        }
    }
    const bool edged=fromEdge[index];
    if(edged)markEdgeTip(child,mask);
    if(!touch && (mask&kMaskTouch))fromEdge[index]=false;   // the lift keeps the bit; the next contact with this index starts fresh
    return edged;
}
static void dispatch(IOService *self,OSObject *event,IOOptionBits options) {
    native_hid_open_stats[2]=native_hid_open_stats[2]+1;
    if(event && call<uint32_t,IOOptionBits>(event,kGetType,kDivGetType,0)==kDigitizer) {
        native_hid_open_stats[3]=native_hid_open_stats[3]+1;
        OSArray *children=*reinterpret_cast<OSArray **>(reinterpret_cast<uint8_t *>(event)+24);
        if(children && OSDynamicCast(OSArray,children) && children->getCount()) {
            // A collection (the driver's touch-screen dispatch): its mask is the union of its fingers', so it takes the bit as well.
            bool any=false;
            for(unsigned i=0;i<children->getCount();++i) {
                OSObject *child=children->getObject(i);
                if(child && child->metaCast("IOHIDEvent"))any|=mark(child);
                else native_touch_edge_stats[3]=native_touch_edge_stats[3]+1;
            }
            if(any) {
                const uint32_t mask=(uint32_t)call<int32_t,uint32_t,IOOptionBits>(event,kGetInteger,kDivGetInteger,kMask,0);
                markEdgeTip(event,mask);
            }
        } else if(!children) mark(event);   // one transducer dispatched on its own
    }
#if __has_feature(ptrauth_calls)
    originalDispatch(self,event,options);
#else
    reinterpret_cast<void (*)(IOService *,OSObject *,IOOptionBits)>(originalDispatch)(self,event,options);
#endif
}
// This device's own event driver gets the wrapped copy; any other driver keeps the original table.
#if __has_feature(ptrauth_calls)
static const uint16_t kSlotDiversity[]={
    0x3771,0x56b7,0xbaa2,0x3607,0x2e4a,0x3a87,0x89a9,0xfffc,0xfc74,0x5635,0xbe60,0x32e5,
    0x9209,0x4a6a,0xedc5,0x5c68,0x6a10,0x7a2a,0xaf75,0x137e,0x0655,0x43aa,0x12e9,0x4578,
    0x4275,0xff53,0x1814,0x122e,0x13f6,0x1d35,0xacb1,0x7eb0,0x1262,0x82eb,0x164e,0x37a5,
    0xb659,0x6c51,0xa20f,0xb3b6,0x6bcb,0x5a20,0x5062,0x00d7,0x7c85,0x8a26,0x3539,0x688b,
    0x1e60,0x1955,0x0689,0xc256,0xa383,0xf021,0x1f0a,0xb4bb,0x8ffc,0xb5b9,0x8764,0x5d96,
    0x80d9,0x0c9c,0x5d0a,0xcbcc,0x617d,0x848a,0x2312,0x3540,0xc257,0x3025,0x9fc2,0x5038,
    0xc666,0x6cc3,0x550c,0xa19a,0xa51b,0x4577,0x573c,0x1a4e,0x6c3d,0xb049,0xc4b2,0xc90d,
    0x7d59,0x4897,0x3c68,0xb085,0x4529,0x639f,0xccfb,0x55eb,0xe933,0xaec3,0x5ec5,0x5219,
    0xc6b2,0x8a43,0x4a20,0xd9f2,0x981a,0xa27f,0xc4f9,0x6b87,0x60a1,0x7e78,0x36aa,0x86ef,
    0x9be9,0x7318,0x93b7,0x638e,0x61a6,0x9175,0x136b,0xdb58,0x4a31,0x0988,0x5393,0xabe0,
    0x0ad9,0x6c99,0xd52d,0xe213,0x308f,0xd78d,0x3a1d,0xa390,0x240b,0x1b89,0x8d3c,0x2652,
    0x7f14,0x0759,0x63c4,0x800f,0x9cc2,0x02ac,0x785f,0xcc6b,0x82cd,0x808e,0x37ce,0xa4c7,
    0xe8de,0xa343,0x4bc0,0xf8a6,0xac7f,0x7974,0xea1b,0x4b35,0x9eb4,0x595a,0x5b2b,0x699e,
    0x2b52,0xf40e,0x0ddb,0x0f88,0x8700,0x36c3,0x058e,0xf16e,0x3a71,0xda1e,0x10b6,0x8654,
    0x96c3,0x4cb5,0x19b8,0x6518,0x5717,0xd2bf,0x09fa,0xad91,0xd335,0x4902,0xae57,0xaad9,
    0x5299,0xe604,0x8660,0x0189,0xc3de,0x41f6,0x5c1e,0xb54e,0xef25,0x4bdd,0xefa8,0x9835,
    0xae71,0x67cf,0xa85e,0x7b4f,0x4abb,0xc0d0,0x1134,0x7eca,0xf128,0xc748,0xa49a,0xde1d,
    0x90ba,0xea29,0xce88,0xc62d,0x0078,0x0dce,0x454b,0xc58b,0xe23b,0x2684,0xcca1,0xfe11,
    0x69fc,0xaaca,0x6518,0x7547,
};
static constexpr unsigned kDriverSlots=sizeof(kSlotDiversity)/sizeof(kSlotDiversity[0]);
static_assert(kDriverSlots>kDispatch && kDriverSlots<=kSlots,"the dispatch slot lies in the table");
static bool installDispatch(IORegistryEntry *driver) {
    if(originalDispatch || !driver || kSlotDiversity[kDispatch]!=kDivDispatch)return false;
    // The table fits these classes only, each checked in 24A446's kernelcache to have exactly these 220 slots with these discriminators:
    // IOHIDEventDriver, and AppleUserHIDEventService, its subclass that drives this device (the user-space HID driver's service).
    const OSMetaClass *meta=driver->getMetaClass();
    const char *name=meta?meta->getClassName():nullptr;
    if(!name || (strcmp(name,"IOHIDEventDriver") && strcmp(name,"AppleUserHIDEventService")))return false;
    void **table=vtableOf(driver);
    void **copy=static_cast<void **>(IOMalloc(kDriverSlots*sizeof(void *)));
    if(!copy)return false;
    unsigned copied=0;
    for(unsigned i=0;i<kDriverSlots;++i) {
        void *entry=table[i];
        void *function=entry?ptrauth_strip(entry,ptrauth_key_function_pointer):nullptr;
        if(!entry || ptrauth_sign_unauthenticated(function,ptrauth_key_function_pointer,
               ptrauth_blend_discriminator(&table[i],kSlotDiversity[i]))!=entry) {
            copied=0;
            break;
        }
        if(i==kDispatch) {
            originalDispatch=reinterpret_cast<Dispatch>(
                ptrauth_sign_unauthenticated(function,ptrauth_key_function_pointer,0));
            function=ptrauth_strip(reinterpret_cast<void *>(&dispatch),ptrauth_key_function_pointer);
        }
        copy[i]=ptrauth_sign_unauthenticated(function,ptrauth_key_function_pointer,ptrauth_blend_discriminator(&copy[i],kSlotDiversity[i]));
        copied=i+1;
    }
    if(copied!=kDriverSlots || !originalDispatch) {
        originalDispatch=nullptr;
        if(copy) IOFree(copy,kDriverSlots*sizeof(void *));
        return false;
    }
    __asm__ volatile("dmb ish":::"memory");
    *reinterpret_cast<void **>(driver)=ptrauth_sign_unauthenticated(copy,ptrauth_key_process_independent_data,
        ptrauth_blend_discriminator(driver,kVptrDiscriminator));
    native_touch_edge_stats[0]=1;
    return true;
}
#else
static bool installDispatch(IORegistryEntry *driver) {
    if(originalDispatch || !driver)return false;
    uintptr_t *table=*reinterpret_cast<uintptr_t **>(driver);
    uintptr_t *copy=static_cast<uintptr_t *>(IOMalloc(kSlots*sizeof(uintptr_t)));
    if(!copy)return false;
    memcpy(copy,table,kSlots*sizeof(uintptr_t));
    originalDispatch=copy[kDispatch];
    copy[kDispatch]=(uintptr_t)&dispatch;
    __asm__ volatile("dmb ish":::"memory");
    *reinterpret_cast<uintptr_t **>(driver)=copy;
    native_touch_edge_stats[0]=1;
    return true;
}
#endif
static IORegistryEntry *hooked[4];
static bool install(IORegistryEntry *driver) {
    if(!driver)return false;
    for(unsigned i=0;i<4;++i) if(hooked[i]==driver)return true;
    unsigned slot=0;
    while(slot<4 && hooked[slot])++slot;
    if(slot==4)return false;
    if(!installDispatch(driver))return false;
    hooked[slot]=driver;
    return true;
}
}  // namespace edge
// Standard HID 1.11 multi-touch Touch Screen (OnePlus erhai TouchScreen/TouchNative port, r52).
// macOS 27.3 direct-touch stack: IOHIDEventDriver parses the eight Finger logical collections,
// marks the event service DisplayIntegrated, and WindowServer/BackBoard routes direct touches
// when the child event service carries the display's displayUUID (matches IOMFBUUID).
class MuyuTouchScreen : public IOHIDDevice {
    OSDeclareDefaultStructors(MuyuTouchScreen)
public:
    IOReturn newReportDescriptor(IOMemoryDescriptor **d) const override {
        if(!d) return kIOReturnBadArgument;
        *d = IOBufferMemoryDescriptor::withBytes(muyutouch::kScreenDescriptor.bytes, muyutouch::kScreenDescriptor.length, kIODirectionNone);
        return *d ? kIOReturnSuccess : kIOReturnNoMemory;
    }
    OSString *newTransportString() const override { return OSString::withCString("SPI"); }
    OSString *newManufacturerString() const override { return OSString::withCString("UniXNU"); }
    OSString *newProductString() const override { return OSString::withCString("Muyu Touch Screen"); }
    OSString *newSerialNumberString() const override { return OSString::withCString("MuyuTouchScreen"); }
    OSNumber *newVendorIDNumber() const override { return OSNumber::withNumber(muyutouch::kScreenVendorId, 32); }
    OSNumber *newProductIDNumber() const override { return OSNumber::withNumber(muyutouch::kScreenProductId, 32); }
    OSNumber *newLocationIDNumber() const override { return OSNumber::withNumber(muyutouch::kScreenLocationId, 32); }
    OSNumber *newPrimaryUsagePageNumber() const override { return OSNumber::withNumber(muyutouch::kPageDigitizer, 32); }
    OSNumber *newPrimaryUsageNumber() const override { return OSNumber::withNumber(muyutouch::kUsageTouchScreen, 32); }
    IOReturn deliverReport(IOMemoryDescriptor *report) { return handleReport(report); }
    // The base-class vtable slots for these two are not in the board's IOHIDDevice binding fixture
    // (NativeHidInput overrides both); defining them here keeps the vtable linkable the same way.
    bool start(IOService *provider) override { return IOHIDDevice::start(provider); }
    void free() override { IOHIDDevice::free(); }
};
OSDefineMetaClassAndStructors(MuyuTouchScreen, IOHIDDevice)

class NativeHidInput : public IOHIDDevice {
    OSDeclareDefaultStructors(NativeHidInput)
    IOWorkLoop *inputLoop=nullptr;
    IOTimerEventSource *timer=nullptr;
    IOCommandGate *gate=nullptr;
    IOBufferMemoryDescriptor *inputReport=nullptr;
    bool gateAdded=false;
    volatile bool stopping=false;
    bool reporting=false;
    int32_t lastMx=840, lastMy=1260;
    bool down=false;
    uint8_t buttons=0;   // report 2 bits held by the hardware buttons
    bool touchEnabled=false;
    // The digitizer is a separate service from the keyboard: backboardd matches digitizers by primary usage page/usage
    // (Digitizer/Touch Screen) and the Built-In flag, which a combined keyboard-first descriptor would not provide.
    bool touchOnly=false;
    // Native HID Touch Screen (r52, OnePlus TouchScreen/TouchNative port)
    MuyuTouchScreen *nativeScreen=nullptr;
    IOBufferMemoryDescriptor *nativeReport=nullptr;
    IONotifier *nativeEventNotifier=nullptr;
    IOService *nativeEventService=nullptr;
    IOLock *nativeLock=nullptr;
    muyutouch::NativeRouter nativeRouter;
    volatile uint32_t nativeSent=0, nativeErrors=0, nativeDropped=0;
    volatile int32_t nativeDispInt=-1, nativeBuiltIn=-1, nativeCollection=-1, nativeUuidOnService=-1;
    uint32_t nativeUsagePage=0, nativeUsage=0;
    char nativeUuid[40]={};
    char nativeEventDriver[64]="none";
    bool eventDriverFound=false;
    uint32_t lastSeq=0;
    // Fingers sent as down in the previous report; a vanished identifier gets one explicit tip-up report.
    int prevIds[TOUCH_FINGERS]={-1,-1,-1,-1,-1,-1,-1,-1,-1,-1};
    int prevX[TOUCH_FINGERS]={},prevY[TOUCH_FINGERS]={};
    static unsigned transformCoordinate(int value,int maximum) {
        if(value<0)value=0;if(value>=maximum)value=maximum-1;
        return (unsigned)((long long)value*32767/(maximum-1));
    }
    // One finger set to the event driver. The touch thread (kits/sheng/TouchProbe.cpp) calls touchNotify after it publishes a frame; there is no timer
    // watching the seqlock any more (it woke the work loop every 8 ms for nothing).
    static void touchNotify(void *context) {
        // Deliver directly on the NVT pump thread. inputLoop->runAction blocks the producer until the
        // workloop services the action, which wedged touch delivery whenever workloop was busy/stuck.
        NativeHidInput *self=static_cast<NativeHidInput *>(context);
        if(self)self->touchSend();
    }
    static IOReturn touchAction(OSObject *owner,void *,void *,void *,void *) {
        NativeHidInput *self=OSDynamicCast(NativeHidInput,owner);if(!self)return kIOReturnSuccess;
        self->touchSend();
        return kIOReturnSuccess;
    }
    void touchSend() {
        NativeHidInput *self=this;
        __atomic_add_fetch(&native_touch_hid_enter,1,__ATOMIC_RELAXED);
        if(!self->hasEventDriverCached()){edge::native_touch_send_stats[1]=edge::native_touch_send_stats[1]+1;return;}
        uint32_t before=native_touch_seq;
        if((before&1) || before==self->lastSeq){edge::native_touch_send_stats[2]=edge::native_touch_send_stats[2]+1;return;}
        __asm__ volatile("dmb ish":::"memory");
        unsigned count=native_touch_count;if(count>TOUCH_FINGERS)count=TOUCH_FINGERS;
        int ids[TOUCH_FINGERS],xs[TOUCH_FINGERS],ys[TOUCH_FINGERS];
        for(unsigned i=0;i<count;++i){ids[i]=native_touch_ids[i];xs[i]=native_touch_xs[i];ys[i]=native_touch_ys[i];}
        __asm__ volatile("dmb ish":::"memory");
        if(native_touch_seq!=before){edge::native_touch_send_stats[3]=edge::native_touch_send_stats[3]+1;return;}      // torn read: retry on the next tick
        self->lastSeq=before;
        {
            static int traceHid = -1, traceHidLast = -1;
            if (traceHid < 0) { unsigned tv = 0; traceHid = (PE_parse_boot_argn("muyu-touch-trace", &tv, sizeof tv) && tv) ? 1 : 0; }
            if (traceHid && (int)count != traceHidLast) {
                if (count) IOLog("MUYUHID down n=%u raw=%d,%d norm=%u,%u\n", count, xs[0], ys[0],
                                 transformCoordinate(xs[0],32000), transformCoordinate(ys[0],21360));
                else IOLog("MUYUHID up\n");
                traceHidLast = (int)count;
            }
        }
        // Sizes follow the axis maxima of the touch core: 32000 long, 21360 short (muyu's true panel,
        // 2026-12-25; the 30480/20320 values were the borrowed sheng panel's geometry), mapped to the same 0..32767 range.
        unsigned char report[1+TOUCH_FINGERS*6+1]={3};
        unsigned slot=0;
        int nextIds[TOUCH_FINGERS],nextX[TOUCH_FINGERS],nextY[TOUCH_FINGERS];
        for(unsigned i=0;i<count && slot<TOUCH_FINGERS;++i,++slot) {
            unsigned x=transformCoordinate(xs[i],32000),y=transformCoordinate(ys[i],21360);
            unsigned char *f=report+1+slot*6;
            f[0]=3;f[1]=(unsigned char)(ids[i]&0xff);f[2]=(unsigned char)x;f[3]=(unsigned char)(x>>8);f[4]=(unsigned char)y;f[5]=(unsigned char)(y>>8);   // tip, valid
            nextIds[slot]=ids[i];nextX[slot]=(int)x;nextY[slot]=(int)y;
        }
        const unsigned downCount=slot;
        if(downCount>=2)edge::native_touch_hid_multi[0]=edge::native_touch_hid_multi[0]+1;
        if(downCount>edge::native_touch_hid_multi[1])edge::native_touch_hid_multi[1]=downCount;
        // Identifiers that were down and are gone: tip up at the last known position. They are matched by identifier, not by slot:
        // the producer packs its fingers, so when one lifts the others move down a slot and a slot match would lift a finger still
        // down and leave the lifted one stuck.
        for(unsigned j=0;j<TOUCH_FINGERS;++j) {
            const int id=self->prevIds[j];
            if(id<0)continue;
            bool kept=false;
            for(unsigned i=0;i<downCount && !kept;++i)kept=(ids[i]&0xff)==(id&0xff);
            if(kept || slot>=TOUCH_FINGERS)continue;
            unsigned char *f=report+1+slot*6;
            f[0]=2;f[1]=(unsigned char)(id&0xff);   // tip up, valid
            f[2]=(unsigned char)self->prevX[j];f[3]=(unsigned char)(self->prevX[j]>>8);
            f[4]=(unsigned char)self->prevY[j];f[5]=(unsigned char)(self->prevY[j]>>8);
            ++slot;edge::native_touch_hid_multi[2]=edge::native_touch_hid_multi[2]+1;
        }
        for(unsigned j=0;j<TOUCH_FINGERS;++j) {
            self->prevIds[j]=j<downCount?nextIds[j]:-1;
            if(j<downCount){self->prevX[j]=nextX[j];self->prevY[j]=nextY[j];}
        }
        if(!slot)return;
        report[1+TOUCH_FINGERS*6]=(unsigned char)slot;
        IOBufferMemoryDescriptor *buffer=IOBufferMemoryDescriptor::withBytes(report,sizeof(report),kIODirectionNone);
        __atomic_add_fetch(&native_touch_hid_bhr,1,__ATOMIC_RELAXED);
        IOReturn result=buffer?self->handleReport(buffer,kIOHIDReportTypeInput,0):kIOReturnNoMemory;
        OSSafeReleaseNULL(buffer);
        native_hid_input_observed(6,result);
        native_touch_hid_reports=native_touch_hid_reports+1;
        edge::native_touch_send_stats[0]=edge::native_touch_send_stats[0]+1;
        edge::native_hid_touch_which[self->touchOnly?1:0]=edge::native_hid_touch_which[self->touchOnly?1:0]+1;
    }
    // The button driver's thread calls buttonsNotify on every change of the pressed set.
    static void buttonsNotify(void *context,uint32_t mask) {
        NativeHidInput *self=static_cast<NativeHidInput *>(context);
        if(self && self->inputLoop)self->inputLoop->runAction(&NativeHidInput::buttonsAction,self,reinterpret_cast<void *>(uintptr_t(mask)));
    }
    static IOReturn buttonsAction(OSObject *owner,void *mask,void *,void *,void *) {
        NativeHidInput *self=OSDynamicCast(NativeHidInput,owner);if(!self)return kIOReturnSuccess;
        self->buttons=static_cast<uint8_t>(uintptr_t(mask)&0xe);
        if(!self->hasEventDriverCached())return kIOReturnSuccess;
        unsigned char report[]={2,static_cast<unsigned char>((self->down?1:0)|self->buttons)};
        IOBufferMemoryDescriptor *buffer=IOBufferMemoryDescriptor::withBytes(report,sizeof(report),kIODirectionNone);
        IOReturn result=buffer?self->handleReport(buffer,kIOHIDReportTypeInput,0):kIOReturnNoMemory;
        OSSafeReleaseNULL(buffer);
        native_hid_input_observed(4,result);
        return kIOReturnSuccess;
    }
    bool hasEventDriverCached() {
        if(!eventDriverFound) {
            IORegistryEntry *driver=eventDriver(this,4);
            eventDriverFound=driver!=nullptr;
            native_hid_touch_evdrv=eventDriverFound?1:0;
            unsigned edgeEnabled=0;
            PE_parse_boot_argn("sheng-touch-edge",&edgeEnabled,sizeof(edgeEnabled));
            if(driver && (touchEnabled || touchOnly) && edgeEnabled) {
                const bool installed=edge::install(driver);
                IOLog("MUYU EDGE hook installed=%d class=%s\n",installed,driver->getMetaClass()->getClassName());
            }
            if(driver)driver->release();
        }
        return eventDriverFound;
    }
    static bool hasEventDriver(IORegistryEntry *parent,unsigned depth) {return eventDriver(parent,depth)!=nullptr;}
    // The IOHIDEventDriver below this device, if one has attached.
    static IORegistryEntry *eventDriver(IORegistryEntry *parent,unsigned depth) {
        if(!depth)return nullptr;
        OSIterator *it=parent->getChildIterator(gIOServicePlane);if(!it)return nullptr;
        IORegistryEntry *found=nullptr;
        while(OSObject *child=it->getNextObject()) {
            IORegistryEntry *entry=OSDynamicCast(IORegistryEntry,child);
            if(entry) {
                found=(entry->metaCast("IOHIDEventDriver")||entry->metaCast("IOHIDEventService"))?entry:eventDriver(entry,depth-1);
                if(found && found!=entry) {
                    // Recursion already retained `found` for us; drop this iterator's retain on `child`.
                    child->release();
                    break;
                }
                if(found) { entry->retain(); child->release(); break; }
            }
            child->release();
        }
        it->release();return found;
    }
    // One-shot property setup from a plain kernel thread (never on inputLoop workloop timer, which holds the
    // workloop command gate and deadlocks IOHIDFamily setProperty). Touches only `driver`, never `iface`.
    static void touchHidWorker(void *arg, wait_result_t) {
        NativeHidInput *self=static_cast<NativeHidInput *>(arg);
        if(self)self->retain();
        for(;;) {
            if(!self)break;
            IOSleep(5);

            uint32_t s=__atomic_load_n(&native_touch_seq,__ATOMIC_ACQUIRE);
            if(s!=self->lastSeq)self->touchSend();
        }
        if(self)self->release();
        thread_terminate_self();
    }
    static void touchBindOnce(void *arg, wait_result_t) {
        NativeHidInput *self=static_cast<NativeHidInput *>(arg);
        if(self)self->retain();
        IOSleep(20000);
        if(self) {
            char uuid[37];touchContainerUuid(uuid);
            for(unsigned i=0;i<30;++i) {
                IORegistryEntry *driver=eventDriver(self,4);   // +1 retained on success
                if(driver) {
                    OSString *uus=OSString::withCString(uuid);
                    driver->setProperty("Built-In",kOSBooleanTrue);
                    driver->setProperty("DisplayIntegrated",kOSBooleanTrue);
                    driver->setProperty("PrimaryUsagePage",(unsigned long long)0x0d,32);
                    driver->setProperty("PrimaryUsage",(unsigned long long)4,32);
                    if(uus){driver->setProperty("displayUUID",uus);driver->setProperty("kUSBContainerID",uus);}
                    OSSafeReleaseNULL(uus);
                    driver->release();
                    native_hid_touch_evdrv=2;   // 2 = event driver found AND bound once
                    break;
                }
                IOSleep(2000);
            }
        }
        if(self)self->release();
        thread_terminate_self();
    }
    static void tick(OSObject *owner,IOTimerEventSource *source) {
        NativeHidInput *self=OSDynamicCast(NativeHidInput,owner);if(!self)return;
        // touchOnly must never touch IORegistry/driver properties from its workloop timer:
        // native_hid_live_checkpoint deadlocked this workloop and over-released IOHIDInterface
        // (OSObject.cpp:224 corruption warning, HIDP stuck empty, NVT pump blocked in publish).
        if(self->touchOnly){source->setTimeoutMS(1000);return;}
        native_hid_live_checkpoint(self);
        if(!self->down && !hasEventDriver(self,4)) {
            native_hid_input_observed(3,0);
            source->setTimeoutMS(1000);
            return;
        }
        native_hid_input_observed(3,1);
        if(!self->down && !native_hid_input_requested()) {source->setTimeoutMS(1000);return;}
        unsigned char report[]={2,static_cast<unsigned char>((self->down?0:1)|self->buttons)};
        IOBufferMemoryDescriptor *buffer=IOBufferMemoryDescriptor::withBytes(report,sizeof(report),kIODirectionNone);
        IOReturn result=buffer?self->handleReport(buffer,kIOHIDReportTypeInput,0):kIOReturnNoMemory;
        OSSafeReleaseNULL(buffer);
        native_hid_input_observed(self->down?5:4,result);
        // Always attempt release, even if down returned an error: input must
        // never be left pressed by an ambiguous report completion.
        if(!self->down) {self->down=true;source->setTimeoutMS(100);}
        else {self->down=false;source->setTimeoutMS(1000);}
    }
public:
    void setTouchOnly() {touchOnly=true;}
    IOWorkLoop *getWorkLoop() const override {return inputLoop;}
    OSString *newTransportString() const override {return OSString::withCString(touchOnly?"SPI":"Virtual");}
    OSString *newProductString() const override {return OSString::withCString(touchOnly?"Offline touch digitizer":"Offline HID input probe");}
    using IOHIDDevice::getReport;
    using IOHIDDevice::setReport;
    IOReturn getReport(IOMemoryDescriptor *report, IOHIDReportType type, IOOptionBits options) override {
        (void)report; (void)type; (void)options; return kIOReturnUnsupported;
    }
    IOReturn setReport(IOMemoryDescriptor *report, IOHIDReportType type, IOOptionBits options) override {
        (void)report; (void)type; (void)options; return kIOReturnUnsupported;
    }
    // Runs on inputLoop workloop thread inside gate->runAction (Opd2515 proven handleReport context).
    static IOReturn submitMouseAction(OSObject *owner, void *bytes, void *length, void *, void *) {
        NativeHidInput *self = OSDynamicCast(NativeHidInput, owner);
        if (!self || self->stopping || !self->inputReport) return kIOReturnNotReady;
        const uintptr_t len = reinterpret_cast<uintptr_t>(length);
        if ((len != 7 && len != 2) || self->reporting) return kIOReturnBadArgument;
        self->reporting = true;
        self->inputReport->setLength(len);
        __atomic_add_fetch(&native_touch_hid_bhr, 1, __ATOMIC_RELAXED);
        IOReturn rc = (self->inputReport->writeBytes(0, bytes, len) == len)
            ? self->handleReport(self->inputReport, kIOHIDReportTypeInput, 0) : kIOReturnNoSpace;
        self->reporting = false;
        native_hid_input_observed(6, (int)rc);
        native_touch_hid_reports = native_touch_hid_reports + 1;
        if (rc == kIOReturnSuccess) __atomic_store_n(&native_hid_touch_evdrv, 2u, __ATOMIC_RELAXED);
        return rc;
    }
    void sendAbsMouseButtons(uint8_t btnMask, int32_t mx, int32_t my, int8_t wheel = 0) {
        if (!gate || stopping) return;
        if (mx < 0) mx = 0; else if (mx > 1679) mx = 1679;
        if (my < 0) my = 0; else if (my > 2519) my = 2519;
        lastMx = mx; lastMy = my;
        uint8_t report[7] = {
            2, static_cast<uint8_t>(btnMask & 0x07),
            static_cast<uint8_t>(mx & 0xff), static_cast<uint8_t>((mx >> 8) & 0xff),
            static_cast<uint8_t>(my & 0xff), static_cast<uint8_t>((my >> 8) & 0xff),
            static_cast<uint8_t>(wheel)
        };
        __atomic_store_n(&native_touch_mouse_x, (unsigned)lastMx, __ATOMIC_RELAXED);
        __atomic_store_n(&native_touch_mouse_y, (unsigned)lastMy, __ATOMIC_RELAXED);
        __atomic_store_n(&native_touch_mouse_btn, (unsigned)(btnMask & 0x07), __ATOMIC_RELAXED);
        __atomic_add_fetch(&native_touch_hid_enter, 1, __ATOMIC_RELAXED);
        gate->runAction(&NativeHidInput::submitMouseAction, report, reinterpret_cast<void *>(uintptr_t(7)));
    }
    void sendConsumer(uint8_t mask) {
        if (!gate || stopping) return;
        uint8_t report[2] = { 3, static_cast<uint8_t>(mask & 0x07) };
        gate->runAction(&NativeHidInput::submitMouseAction, report, reinterpret_cast<void *>(uintptr_t(2)));
    }
    static void touchMouseWorker(void *arg, wait_result_t) {
        NativeHidInput *self = static_cast<NativeHidInput *>(arg);
        if (self) self->retain();
        // Cursor mapping is UNCHANGED from r45 (user-verified accurate on clean root):
        // native_touch_ys = 21359 - yLin; unfold O81 two half-reversed row blocks to physical Y.
        // Button pulses always use self->lastMx/lastMy (last reported hover position, opd2515 sendMouseFrame
        // pattern) — NEVER coordinates derived from an n==0 empty frame.
        // r50 touch mouse UX:
        //  - A second finger never moves the cursor: it stays where the first finger put it (no centroid jump
        //    before a two-finger right click). Two-finger motion is a scroll gesture, not a pointer move.
        //  - Two-finger vertical swipe sends the HID Wheel byte (report byte 6, already declared in
        //    absMouseDescriptor) after an 18 px deadzone; a scrolled gesture never becomes a right click.
        //  - Drag commits on 14 px travel or 200 ms hold and presses at the initial touch point so the item
        //    grabbed is the one under the finger; click pulses are shorter (8 ms hover + 36 ms down).
        bool epochActive = false, leftDown = false, multiSeen = false, everLeftDown = false, twoScrolled = false;
        unsigned multiPolls = 0, upPolls = 0;
        uint64_t startNs = 0, twoStartNs = 0;
        int startX = 0, startYPhys = 0, startMx = 0, startMy = 0;
        long long maxMoveSq = 0, twoMaxMoveSq = 0;
        int twoRefX = 0, twoRefY = 0, lastCentroidY = 0;
        long long scrollAccum = 0;
        unsigned wheelOn = 1;
        PE_parse_boot_argn("muyu-touch-wheel", &wheelOn, sizeof wheelOn);
        // 1 raw unit = 0.1 physical pixel on both axes (32000/3200 == 10, 21360/2136 == 10).
        const long long kDragMoveSq = 140LL * 140LL;    // 14 px physical: start a drag
        const unsigned kDragHoldMs = 200;               // hold this long to start a drag in place
        const long long kTwoSlopSq = 400LL * 400LL;     // 40 px physical: two-finger tap slop
        const long long kScrollStartSq = 180LL * 180LL; // 18 px physical: begin scrolling / cancel right click
        const long long kWheelUnit = 60;                // raw units per wheel notch (6 physical px)
        for (;;) {
            if (!self || self->stopping) break;
            IOSleep(8);
            uint32_t s1 = __atomic_load_n(&native_touch_seq, __ATOMIC_ACQUIRE);
            if (s1 & 1) continue;
            unsigned n = __atomic_load_n(&native_touch_count, __ATOMIC_RELAXED);
            if (n > 12) n = 12;
            long long sumX = 0, sumYPhys = 0;
            for (unsigned i = 0; i < n; ++i) {
                int xi = native_touch_xs[i], yi = native_touch_ys[i];
                if (xi < 0) xi = 0; else if (xi > 31999) xi = 31999;
                if (yi < 0) yi = 0; else if (yi > 21359) yi = 21359;
                int yl = 21359 - yi;
                int yp = (yl < 10680) ? (10680 - yl) : (32040 - yl);
                if (yp < 0) yp = 0; else if (yp > 21359) yp = 21359;
                sumX += xi; sumYPhys += yp;
            }
            int x0 = n ? native_touch_xs[0] : 0, y0 = n ? native_touch_ys[0] : 0;
            __asm__ volatile("dmb ish" ::: "memory");
            uint32_t s2 = __atomic_load_n(&native_touch_seq, __ATOMIC_ACQUIRE);
            if (s1 != s2) continue;
            if (x0 < 0) x0 = 0; else if (x0 > 31999) x0 = 31999;
            if (y0 < 0) y0 = 0; else if (y0 > 21359) y0 = 21359;
            int yLin0 = 21359 - y0;
            int yPhys0 = (yLin0 < 10680) ? (10680 - yLin0) : (32040 - yLin0);
            if (yPhys0 < 0) yPhys0 = 0; else if (yPhys0 > 21359) yPhys0 = 21359;
            int mx = (int)(((long long)x0 * 1679) / 31999);
            int my = (int)(((long long)yPhys0 * 2519) / 21359);
            int cx = n ? (int)(sumX / n) : 0;
            int cy = n ? (int)(sumYPhys / n) : 0;

            uint64_t nowNs = 0;
            absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);

            if (n > 0) {
                if (!epochActive) {
                    epochActive = true;
                    leftDown = false; everLeftDown = false; multiSeen = false; twoScrolled = false;
                    multiPolls = (n >= 2) ? 1 : 0; upPolls = 0;
                    startX = x0; startYPhys = yPhys0;
                    startMx = mx; startMy = my;
                    twoRefX = cx; twoRefY = cy; lastCentroidY = cy;
                    maxMoveSq = 0; twoMaxMoveSq = 0; scrollAccum = 0;
                    startNs = nowNs; twoStartNs = nowNs;
                    self->sendAbsMouseButtons(0, mx, my, 0);
                    continue;
                }
                upPolls = 0;
                if (n >= 2) { if (multiPolls < 1000000u) multiPolls++; }

                if (!multiSeen && multiPolls >= 2) {
                    // Genuine two-finger overlap confirmed: from here this touch never commits a new left click/drag,
                    // and the cursor stays where the first finger put it (never jumps to the centroid).
                    multiSeen = true;
                    twoRefX = cx; twoRefY = cy; lastCentroidY = cy;
                    twoMaxMoveSq = 0; twoStartNs = nowNs; scrollAccum = 0; twoScrolled = false;
                    if (leftDown) {
                        // Finger was already dragging and a 2nd finger joined: release left cleanly first.
                        leftDown = false;
                        self->sendAbsMouseButtons(0, self->lastMx, self->lastMy, 0);
                    }
                }

                if (leftDown) {
                    // Single-finger drag / hold in progress: keep left down and track finger.
                    if (mx != self->lastMx || my != self->lastMy) {
                        self->sendAbsMouseButtons(1, mx, my, 0);
                    }
                } else if (multiSeen) {
                    // Two-finger gesture: cursor frozen; vertical centroid motion scrolls after a deadzone.
                    if (n >= 2) {
                        long long dx = cx - twoRefX, dy = cy - twoRefY;
                        long long d2 = dx * dx + dy * dy;
                        if (d2 > twoMaxMoveSq) twoMaxMoveSq = d2;
                        if (twoMaxMoveSq > kScrollStartSq) twoScrolled = true;
                        if (twoScrolled && wheelOn) {
                            scrollAccum += (long long)(cy - lastCentroidY);
                            if (scrollAccum >= kWheelUnit || scrollAccum <= -kWheelUnit) {
                                long long steps = scrollAccum / kWheelUnit;
                                if (steps > 12) steps = 12; else if (steps < -12) steps = -12;
                                scrollAccum -= steps * kWheelUnit;
                                self->sendAbsMouseButtons(0, self->lastMx, self->lastMy, (int8_t)steps);
                            }
                        }
                        lastCentroidY = cy;
                    }
                } else if (n == 1 && multiPolls == 0) {
                    // Single-finger tap window: hover follows finger; commit drag on >14 px travel or >=200 ms hold,
                    // and only while no second finger has appeared yet (multiPolls == 0 avoids slot-swap jumps).
                    long long dx = x0 - startX, dy = yPhys0 - startYPhys;
                    long long d2 = dx * dx + dy * dy;
                    if (d2 > maxMoveSq) maxMoveSq = d2;
                    unsigned elapsedMs = (unsigned)((nowNs - startNs) / 1000000ULL);
                    if (maxMoveSq > kDragMoveSq || elapsedMs >= kDragHoldMs) {
                        // Press at the initial touch point, then let the next poll move the drag to the finger.
                        self->sendAbsMouseButtons(1, startMx, startMy, 0);
                        if (mx != startMx || my != startMy) self->sendAbsMouseButtons(1, mx, my, 0);
                        leftDown = true;
                        everLeftDown = true;
                    } else if (mx != self->lastMx || my != self->lastMy) {
                        self->sendAbsMouseButtons(0, mx, my, 0);
                    }
                }
                // n >= 2 before multi is confirmed: hold the cursor still for the ~8 ms confirmation window.
            } else if (epochActive) {
                // Release debounce: ignore 1-2 poll (~8-16 ms) contact dropouts common between two-finger placement.
                if (++upPolls >= 3) {
                    unsigned totalMs = (unsigned)((nowNs - startNs) / 1000000ULL);
                    unsigned twoMs = (unsigned)((nowNs - twoStartNs) / 1000000ULL);
                    int rx = self->lastMx, ry = self->lastMy;
                    if (leftDown) {
                        // Release left drag at last known finger/cursor position.
                        self->sendAbsMouseButtons(0, rx, ry, 0);
                    } else if (multiSeen) {
                        if (!everLeftDown && !twoScrolled && totalMs <= 400 && twoMs <= 300 && twoMaxMoveSq <= kTwoSlopSq) {
                            // Two-finger tap -> right click pulse at the first finger's cursor position.
                            self->sendAbsMouseButtons(0, rx, ry, 0);
                            IOSleep(8);
                            self->sendAbsMouseButtons(2, rx, ry, 0);
                            IOSleep(36);
                            self->sendAbsMouseButtons(0, rx, ry, 0);
                        } else if (twoScrolled) {
                            self->sendAbsMouseButtons(0, rx, ry, 0);
                        }
                    } else {
                        // Single-finger quick tap -> clean left click pulse at cursor position.
                        self->sendAbsMouseButtons(0, rx, ry, 0);
                        IOSleep(8);
                        self->sendAbsMouseButtons(1, rx, ry, 0);
                        IOSleep(36);
                        self->sendAbsMouseButtons(0, rx, ry, 0);
                    }
                    epochActive = false;
                    leftDown = false;
                    multiSeen = false;
                    everLeftDown = false;
                    twoScrolled = false;
                    multiPolls = 0;
                    upPolls = 0;
                }
            }
        }
        if (self) self->release();
        thread_terminate_self();
    }

    // ---- Native HID Touch Screen worker (r52) -------------------------------------------------------
    static bool nativeOwnsEventService(MuyuTouchScreen *screen, IOService *service) {
        if(!screen || !service) return false;
        IOService *p=service->getProvider();
        for(unsigned depth=0; p && depth<8; ++depth) { if(p==screen) return true; p=p->getProvider(); }
        return false;
    }
    static void adoptNativeEvent(NativeHidInput *self, IOService *service) {
        if(!self || !service) return;
        OSString *uuid=OSString::withCString(self->nativeUuid);
        if(uuid) { service->setProperty("displayUUID", uuid); uuid->release(); }
        if(self->nativeLock) IOLockLock(self->nativeLock);
        IOService *old=self->nativeEventService;
        self->nativeEventService=service;
        service->retain();
        if(self->nativeLock) IOLockUnlock(self->nativeLock);
        if(old) old->release();
        auto flag=[service](const char *key)->int32_t {
            const OSObject *o=service->getProperty(key);
            return o==kOSBooleanTrue ? 1 : (o==kOSBooleanFalse ? 0 : -1);
        };
        self->nativeDispInt=flag("DisplayIntegrated");
        self->nativeBuiltIn=flag("Built-In");
        const OSDictionary *dig=OSDynamicCast(OSDictionary, service->getProperty("Digitizer"));
        const OSObject *cd=dig ? dig->getObject("collectionDispatch") : nullptr;
        self->nativeCollection=cd==kOSBooleanTrue ? 1 : (cd==kOSBooleanFalse ? 0 : -1);
        const OSNumber *pg=OSDynamicCast(OSNumber, service->getProperty("PrimaryUsagePage"));
        const OSNumber *us=OSDynamicCast(OSNumber, service->getProperty("PrimaryUsage"));
        self->nativeUsagePage=pg ? pg->unsigned32BitValue() : 0;
        self->nativeUsage=us ? us->unsigned32BitValue() : 0;
        OSObject *u=service->copyProperty("displayUUID");
        self->nativeUuidOnService=OSDynamicCast(OSString, u) ? 1 : 0;
        if(u) u->release();
        const OSMetaClass *mc=service->getMetaClass();
        const char *cn=mc ? mc->getClassName() : nullptr;
        snprintf(self->nativeEventDriver, sizeof self->nativeEventDriver, "%s", cn ? cn : "?");
        IOLog("MUYU-TSCREEN: event service %s DisplayIntegrated=%d Built-In=%d collectionDispatch=%d usage=%#x/%#x displayUUID=%d\n",
              self->nativeEventDriver, (int)self->nativeDispInt, (int)self->nativeBuiltIn, (int)self->nativeCollection,
              (unsigned)self->nativeUsagePage, (unsigned)self->nativeUsage, (int)self->nativeUuidOnService);
    }
    static bool nativeEventPublished(void *target, void *, IOService *service, IONotifier *) {
        NativeHidInput *self=static_cast<NativeHidInput *>(target);
        if(!self || !self->nativeScreen || !service) return true;
        if(!nativeOwnsEventService(self->nativeScreen, service)) return true;
        adoptNativeEvent(self, service);
        native_touch_native_stats[1]=1;
        return true;
    }
    static void touchNativeWorker(void *arg, wait_result_t) {
        NativeHidInput *self=static_cast<NativeHidInput *>(arg);
        if(self) self->retain();
        if(!self) { thread_terminate_self(); return; }
        touchContainerUuid(self->nativeUuid);
        self->nativeLock=IOLockAlloc();
        self->nativeReport=IOBufferMemoryDescriptor::withCapacity(muyutouch::kScreenReportBytes, kIODirectionNone);
        bool ok=self->nativeLock && self->nativeReport;
        if(ok) {
            self->nativeReport->setLength(muyutouch::kScreenReportBytes);
            OSDictionary *match=IOService::serviceMatching("IOHIDEventService");
            if(match) {
                self->nativeEventNotifier=IOService::addMatchingNotification(gIOFirstPublishNotification, match,
                    &NativeHidInput::nativeEventPublished, self, nullptr);
                match->release();
            }
            auto *screen=new MuyuTouchScreen;
            ok=screen && screen->init();
            if(ok) {
                // Set before registerService: IOHIDEventDriver's child publish can happen synchronously
                // and the first-publish notification compares against nativeScreen.
                self->nativeScreen=screen;
                screen->setProperty("Built-In", kOSBooleanTrue);
                screen->setProperty("DisplayIntegrated", kOSBooleanTrue);
                screen->setProperty("DigitizerCollectionDispatch", kOSBooleanTrue);
                OSString *uuid=OSString::withCString(self->nativeUuid);
                if(uuid) { screen->setProperty("displayUUID", uuid); uuid->release(); }
                IOService *provider=self->getProvider();
                ok=provider && screen->attach(provider);
                if(ok) ok=screen->start(provider);
                if(ok) screen->registerService();
                if(!ok) {
                    self->nativeScreen=nullptr;
                    if(provider && screen->getProvider()) screen->detach(provider);
                    screen->release();
                    screen=nullptr;
                }
            }
        }
        if(!ok) {
            IOLog("MUYU-TSCREEN: native screen failed (lock=%d report=%d); falling back to mouse emitter\n",
                  self->nativeLock ? 1 : 0, self->nativeReport ? 1 : 0);
            native_touch_native_stats[7]=0xdead0001u;
            thread_t wt=nullptr;
            if(kernel_thread_start(touchMouseWorker, self, &wt)==KERN_SUCCESS) thread_deallocate(wt);
            if(self) self->release();
            thread_terminate_self();
            return;
        }
        native_touch_native_stats[0]=1;
        IOLog("MUYU-TSCREEN: published %u-byte descriptor displayUUID=%s\n",
              (unsigned)muyutouch::kScreenDescriptor.length, self->nativeUuid);
        unsigned lastLoggedSent=0, lastLoggedDowns=0;
        uint64_t startedNs=0;
        absolutetime_to_nanoseconds(mach_absolute_time(), &startedNs);
        unsigned loggedEvents=0, loopCount=0;
        for(;;) {
            if(!self || self->stopping) break;
            IOSleep(8);
            if(++loopCount==1250 && self->nativeEventService==nullptr) {
                // No IOHIDEventDriver child after ~10 s: keep the tablet usable with the mouse emitter.
                IOLog("MUYU-TSCREEN: no event service after 10s; falling back to mouse emitter\n");
                native_touch_native_stats[7]=0xdead0002u;
                thread_t fwt=nullptr;
                if(kernel_thread_start(touchMouseWorker, self, &fwt)==KERN_SUCCESS) thread_deallocate(fwt);
                break;
            }
            uint32_t s1=__atomic_load_n(&native_touch_seq, __ATOMIC_ACQUIRE);
            if(s1 & 1u) continue;
            unsigned n=__atomic_load_n(&native_touch_count, __ATOMIC_RELAXED);
            if(n>10) n=10;
            int xs[10]={}, ys[10]={}, ids[10]={};
            for(unsigned i=0;i<n;++i) { xs[i]=native_touch_xs[i]; ys[i]=native_touch_ys[i]; ids[i]=native_touch_ids[i]; }
            __asm__ volatile("dmb ish" ::: "memory");
            uint32_t s2=__atomic_load_n(&native_touch_seq, __ATOMIC_ACQUIRE);
            if(s1!=s2) continue;
            muyutouch::NativeContact nc[10];
            unsigned outCount=0;
            unsigned usedIds=0;
            for(unsigned i=0;i<n && outCount<10;++i) {
                int x=xs[i]; if(x<0) x=0; else if(x>31999) x=31999;
                int yr=ys[i]; if(yr<0) yr=0; else if(yr>21359) yr=21359;
                int yl=21359-yr;
                int yp=(yl<10680) ? (10680-yl) : (32040-yl);
                if(yp<0) yp=0; else if(yp>21359) yp=21359;
                unsigned id=ids[i] ? (unsigned)(ids[i]&0x1f) : (i+1);
                if(!id || id>30 || (usedIds & (1u<<id))) id=(i+1);
                if(usedIds & (1u<<id)) continue;
                usedIds |= 1u<<id;
                nc[outCount].id=(uint8_t)id; nc[outCount].palm=false; nc[outCount].x=x; nc[outCount].y=yp;
                ++outCount;
            }
            muyutouch::NativeOut out;
            muyutouch::nativeUpdate(self->nativeRouter, nc, outCount, 32000, 21360, out);
            for(unsigned r=0;r<out.count;++r) {
                memcpy(self->nativeReport->getBytesNoCopy(), out.report[r], muyutouch::kScreenReportBytes);
                IOReturn rc=self->nativeScreen->deliverReport(self->nativeReport);
                if(rc==kIOReturnOffline) { __atomic_add_fetch(&self->nativeDropped,1u,__ATOMIC_RELAXED); continue; }
                __atomic_add_fetch(&self->nativeSent,1u,__ATOMIC_RELAXED);
                if(rc!=kIOReturnSuccess) {
                    const uint32_t e=__atomic_add_fetch(&self->nativeErrors,1u,__ATOMIC_RELAXED);
                    if(e<=5) IOLog("MUYU-TSCREEN: handleReport rc=%x\n",(unsigned)rc);
                }
            }
            native_touch_native_stats[2]=self->nativeSent;
            native_touch_native_stats[3]=self->nativeErrors;
            native_touch_native_stats[4]=self->nativeRouter.downs;
            native_touch_native_stats[5]=self->nativeRouter.ups;
            native_touch_native_stats[6]=self->nativeRouter.maxFingers;
            // Periodically log once the first touch happens or state changes.
            const unsigned downs=self->nativeRouter.downs, sent=self->nativeSent;
            uint64_t nowNs=0; absolutetime_to_nanoseconds(mach_absolute_time(), &nowNs);
            const bool stateChanged=(downs!=lastLoggedDowns);
            const bool periodic=(nowNs-startedNs>2000000000ULL && sent!=lastLoggedSent);
            if((stateChanged || periodic) && loggedEvents<40) {
                IOLog("MUYU-TSCREEN: evdrv=%s adopted=%d dispint=%d builtin=%d coll=%d usage=%#x/%#x uuid_on_svc=%d sent=%u err=%u downs=%u ups=%u max=%u\n",
                      self->nativeEventDriver, self->nativeEventService?1:0, (int)self->nativeDispInt,
                      (int)self->nativeBuiltIn, (int)self->nativeCollection, (unsigned)self->nativeUsagePage,
                      (unsigned)self->nativeUsage, (int)self->nativeUuidOnService, sent,
                      (unsigned)self->nativeErrors, downs, self->nativeRouter.ups, (unsigned)self->nativeRouter.maxFingers);
                ++loggedEvents;
                lastLoggedSent=sent;
                lastLoggedDowns=downs;
            }
        }
        if(self->nativeEventNotifier) { self->nativeEventNotifier->remove(); self->nativeEventNotifier=nullptr; }
        if(self->nativeScreen) {
            muyutouch::NativeOut out;
            muyutouch::nativeCancel(self->nativeRouter, out);
            for(unsigned r=0;r<out.count;++r) {
                memcpy(self->nativeReport->getBytesNoCopy(), out.report[r], muyutouch::kScreenReportBytes);
                self->nativeScreen->deliverReport(self->nativeReport);
            }
            self->nativeScreen->terminate(kIOServiceSynchronous);
            self->nativeScreen->release();
            self->nativeScreen=nullptr;
        }
        OSSafeReleaseNULL(self->nativeEventService);
        OSSafeReleaseNULL(self->nativeReport);
        if(self->nativeLock) { IOLockFree(self->nativeLock); self->nativeLock=nullptr; }
        if(self) self->release();
        thread_terminate_self();
    }

    // Physical power / volume keys: read-only SPMI v7 observer polling (same layout and registers verified on
    // muyu gm152: PON PPID 0x013 RT_STS 0x10 bit7=Power bit6=VolDown; PMXR2230 GPIO PPID 0x18d RT_STS bit0 active-low=VolUp).
    // Reports via our existing NativeHidInput device as Consumer Report ID 3 (Power 0x30, VolUp 0xe9, VolDown 0xea)
    // inside gate->runAction on inputLoop. Deliberately NOT Buttons27's MuyuButtonsHID (which lacked getReport/setReport
    // overrides and was hijacked to switch touch calibration modes).
    struct PhysButtonDebounce {
        uint8_t candidate = 0, stable = 0, samples = 0;
        bool update(bool valid, uint8_t value) {
            if (!valid) { samples = 0; return false; }
            if (!samples || value != candidate) { candidate = value; samples = 1; return false; }
            if (samples < 3) ++samples;
            if (samples != 3 || stable == candidate) return false;
            stable = candidate;
            return true;
        }
    };
    static int readObserverReg(volatile uint32_t *obs, int apid, uint8_t reg, uint8_t *out) {
        // SPMI v7 observer channel: 0x8000 per EE (EE=0), 0x20 per APID; CMD@0x00, STATUS@0x08, RDATA0@0x18.
        volatile uint32_t *ch = obs + (0x20u * (unsigned)apid) / 4;
        ch[0] = (1u << 27) | ((uint32_t)reg << 4); // OP_EXT_READL, byte count 1 (bc=0)
        for (unsigned k = 0; k < 100000; ++k) {
            uint32_t st = ch[0x08 / 4];
            if (st & 1u) {
                if (st & 0xeu) return 2;
                *out = static_cast<uint8_t>(ch[0x18 / 4] & 0xffu);
                return 0;
            }
        }
        return 1;
    }
    static IOMemoryMap *mapPhysWindow(uint64_t phys, uint64_t size) {
        IODeviceMemory *m = IODeviceMemory::withRange(phys, size);
        IOMemoryMap *map = m ? m->map(kIOMapAnywhere | kIOMapInhibitCache) : nullptr;
        OSSafeReleaseNULL(m);
        return map;
    }
    static void buttonWorker(void *arg, wait_result_t) {
        NativeHidInput *self = static_cast<NativeHidInput *>(arg);
        if (self) self->retain();
        IOSleep(2500); // let IOHIDEventDriver attach to our service before first report
        IOMemoryMap *coreMap = mapPhysWindow(0xc400000ULL, 0x3000);
        IOMemoryMap *cnfgMap = mapPhysWindow(0xc42d000ULL, 0x4000);
        IOMemoryMap *obsMap = nullptr;
        volatile uint32_t *core = coreMap ? reinterpret_cast<volatile uint32_t *>(coreMap->getVirtualAddress()) : nullptr;
        volatile uint32_t *cnfg = cnfgMap ? reinterpret_cast<volatile uint32_t *>(cnfgMap->getVirtualAddress()) : nullptr;
        int pon = -1, gpio = -1;
        uint32_t obsBytes = 0;
        if (core && cnfg) {
            uint32_t ver = core[0];
            uint32_t count = core[0x04 / 4] & 0x7ffu;
            if (ver >= 0x70000000u && ver < 0x80000000u && count > 0 && count <= 1024) {
                uint32_t gpioPpid = 0x18d;
                PE_parse_boot_argn("muyu-volup-ppid", &gpioPpid, sizeof(gpioPpid));
                if (!gpioPpid) gpioPpid = 0x18d;
                for (uint32_t i = 0; i < count; ++i) {
                    uint32_t amap = core[(0x2000 + i * 4) / 4];
                    if (!amap || !(amap & (1u << 24)) || (cnfg[i] & 7u) != 0) continue;
                    uint32_t ppid = (amap >> 8) & 0xfffu;
                    if (ppid == 0x013u && pon < 0) pon = (int)i;
                    if (ppid == gpioPpid && gpio < 0) gpio = (int)i;
                }
                if (pon >= 0) {
                    obsBytes = ((0x20u * count) + 0xfffu) & ~0xfffu;
                    obsMap = mapPhysWindow(0xc440000ULL, obsBytes);
                }
            }
        }
        OSSafeReleaseNULL(cnfgMap);
        OSSafeReleaseNULL(coreMap);
        volatile uint32_t *obs = obsMap ? reinterpret_cast<volatile uint32_t *>(obsMap->getVirtualAddress()) : nullptr;
        IOLog("NativeHidInput buttons: observer=%p PON apid=%d GPIO apid=%d\n", obs, pon, gpio);
        PhysButtonDebounce deb;
        uint8_t delivered = 0;
        if (obs && pon >= 0) {
            self->sendConsumer(0); // explicit all-released initial state
            for (;;) {
                if (!self || self->stopping) break;
                uint8_t rt = 0;
                int rc = readObserverReg(obs, pon, 0x10, &rt);
                uint8_t gpioState = 0xff;
                uint8_t mask = 0;
                if (rc == 0) {
                    if (rt & (1u << 7)) mask |= 0x01; // Power -> 0x30 (report byte bit0)
                    if (rt & (1u << 6)) mask |= 0x04; // VolDown -> 0xea (report byte bit2)
                }
                if (gpio >= 0 && readObserverReg(obs, gpio, 0x10, &gpioState) == 0 && !(gpioState & 1u))
                    mask |= 0x02; // VolUp active low -> 0xe9 (report byte bit1)
                if (deb.update(rc == 0, mask) && deb.stable != delivered) {
                    uint8_t nextMask = deb.stable & 0x07;
                    self->sendConsumer(nextMask);
                    if (self->stopping) break;
                    delivered = nextMask;
                }
                IOSleep(15);
            }
        }
        OSSafeReleaseNULL(obsMap);
        if (self) self->release();
        thread_terminate_self();
    }
    static void fastbootMarkWorker(void *arg, wait_result_t) {
        NativeHidInput *self = static_cast<NativeHidInput *>(arg);
        if (self) self->retain();
        IOSleep(8000);
        if (self && !self->stopping && &boot_reset_probe && &boot_reset_mark_bootloader) {
            char probeTxt[256] = {}, markTxt[160] = {};
            int prc = boot_reset_probe(probeTxt, sizeof(probeTxt));
            int mrc = (prc == 0) ? boot_reset_mark_bootloader(markTxt, sizeof(markTxt)) : -1;
            IOLog("Muyu: SDAM reboot-to-fastboot probe rc=%d mark rc=%d (%s)\n", prc, mrc, markTxt);
        }
        if (self) self->release();
        thread_terminate_self();
    }
    IOReturn newReportDescriptor(IOMemoryDescriptor **out) const override {
        if(!out)return kIOReturnBadArgument;
        unsigned char combined[sizeof(descriptor)+sizeof(touchDescriptor)];
        size_t size;
        if(touchOnly){size=sizeof(absMouseDescriptor);memcpy(combined,absMouseDescriptor,size);}
        else{
            if(touchEnabled){
                // Muyu 24A446: the first application collection supplies the primary usage at service registration.
                // Digitizer-first is the arrangement the working MuyuButtonsHID touch device uses; the keyboard
                // collection stays in the same descriptor for the native event driver.
                size=sizeof(touchDescriptor);memcpy(combined,touchDescriptor,size);
                memcpy(combined+size,descriptor,sizeof(descriptor));size+=sizeof(descriptor);
            } else {
                size=sizeof(descriptor);memcpy(combined,descriptor,size);
            }
        }
        *out=IOBufferMemoryDescriptor::withBytes(combined,size,kIODirectionNone);
        return *out?kIOReturnSuccess:kIOReturnNoMemory;
    }
    bool start(IOService *provider) override {
        unsigned touch=0;
        inputLoop=IOWorkLoop::workLoop();if(!inputLoop)return false;
        if(touchOnly) {
            // Opd2515 macOS 27.3 pattern: IOCommandGate on inputLoop + preallocated inputReport, no timer on loop.
            gate=IOCommandGate::commandGate(this);
            if(!gate || inputLoop->addEventSource(gate)!=kIOReturnSuccess) return false;
            gateAdded=true;
            inputReport=IOBufferMemoryDescriptor::withCapacity(16,kIODirectionNone);
            if(!inputReport) return false;
            setProperty("HIDDefaultBehavior",kOSBooleanTrue);
            if(!IOHIDDevice::start(provider)) return false;
            unsigned nativeTouch=1;
            PE_parse_boot_argn("muyu-touch-native",&nativeTouch,sizeof(nativeTouch));
            thread_t wt=nullptr;
            if(nativeTouch!=0) {
                if(kernel_thread_start(touchNativeWorker,this,&wt)==KERN_SUCCESS) thread_deallocate(wt);
            } else {
                if(kernel_thread_start(touchMouseWorker,this,&wt)==KERN_SUCCESS) thread_deallocate(wt);
            }
            unsigned physButtons=1;
            PE_parse_boot_argn("muyu-phys-buttons",&physButtons,sizeof(physButtons));
            if(physButtons!=0){thread_t bt=nullptr;if(kernel_thread_start(buttonWorker,this,&bt)==KERN_SUCCESS)thread_deallocate(bt);}
            unsigned rbFast=0;
            PE_parse_boot_argn("muyu-reboot-fastboot",&rbFast,sizeof(rbFast));
            if(rbFast==1){thread_t mt=nullptr;if(kernel_thread_start(fastbootMarkWorker,this,&mt)==KERN_SUCCESS)thread_deallocate(mt);}
            return true;
        }
        setProperty("HIDDefaultBehavior",true);
        touchEnabled=PE_parse_boot_argn("sheng-touch-hid",&touch,sizeof(touch)) && touch==1;
        if(touchEnabled){
            setProperty("Built-In",true);setProperty("DisplayIntegrated",true);setProperty("DigitizerCollectionDispatch",true);
        }
        if(!IOHIDDevice::start(provider))return false;
        timer=IOTimerEventSource::timerEventSource(this,tick);
        if(!timer || inputLoop->addEventSource(timer)!=kIOReturnSuccess) {
            OSSafeReleaseNULL(timer);IOHIDDevice::stop(provider);return false;
        }
        if(touchEnabled) {
            if(&native_touch_set_sink)native_touch_set_sink(&NativeHidInput::touchNotify,this);
            edge::native_hid_sink_device=1;
        }
        if(&native_buttons_set_sink)native_buttons_set_sink(&NativeHidInput::buttonsNotify,this);
        setProperty("OfflineInputProbe",true);
        native_hid_input_observed(2,0);
        timer->setTimeoutMS(1000);
        return true;
    }
    void stop(IOService *provider) override {
        stopping = true;
        if(touchEnabled && !touchOnly && &native_touch_set_sink)native_touch_set_sink(nullptr,nullptr);
        if(!touchOnly && &native_buttons_set_sink)native_buttons_set_sink(nullptr,nullptr);
        IOHIDDevice::stop(provider);
    }
    void free() override {
        if(gateAdded && inputLoop && gate){inputLoop->removeEventSource(gate);gateAdded=false;}
        OSSafeReleaseNULL(inputReport);OSSafeReleaseNULL(gate);OSSafeReleaseNULL(timer);
        OSSafeReleaseNULL(inputLoop);
        IOHIDDevice::free();
    }
};
OSDefineMetaClassAndStructors(NativeHidInput,IOHIDDevice)
extern "C" IOService *native_hid_input_allocate(void) {return new NativeHidInput;}
extern "C" IOService *native_hid_touch_allocate(void) {NativeHidInput *device=new NativeHidInput;if(device)device->setTouchOnly();return device;}
