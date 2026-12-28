// SPDX-License-Identifier: BSD-2-Clause-Patent
// Standard HID 1.11 multi-touch Touch Screen + native direct-touch slot router for muyu.
// Ported from the OnePlus Pad 2 Pro project:
//   drivers/common/touch/TouchScreenHid.h + TouchNative.h + TouchDisplaySync.h
//   (origin lenzhang/UniXNU-xiaomipad8pro PianoTouch, adapted by yzddmr6/onepluspad-2pro-macos)
// Panel size and product strings are for muyu (3200x2136, 236.6x157.9 mm).
#ifndef MUYU_TOUCH_NATIVE_H
#define MUYU_TOUCH_NATIVE_H
#include <stdint.h>

namespace muyutouch {

constexpr uint32_t kScreenVendorId = 0x1af4;
constexpr uint32_t kScreenProductId = 0x5453;
constexpr uint32_t kScreenLocationId = 0x45545300;
constexpr unsigned kScreenSlots = 8;
constexpr unsigned kScreenSlotBytes = 6;
constexpr unsigned kScreenReportBytes = 1 + kScreenSlots * kScreenSlotBytes;   // 49
constexpr uint8_t kScreenReportId = 1;
constexpr int32_t kScreenMax = 32767;
constexpr int32_t kScreenPhysW = 2366;   // 0.1 mm
constexpr int32_t kScreenPhysH = 1579;

constexpr uint8_t kPageGenericDesktop = 0x01, kPageDigitizer = 0x0d;
constexpr uint8_t kUsageX = 0x30, kUsageY = 0x31;
constexpr uint8_t kUsageTouchScreen = 0x04, kUsageFinger = 0x22, kUsageInRange = 0x32, kUsageUntouch = 0x34,
                  kUsageTipSwitch = 0x42, kUsageTouchValid = 0x47, kUsageContactId = 0x51;
constexpr uint8_t kSlotTip = 0x01, kSlotInRange = 0x02, kSlotValid = 0x04, kSlotUntouch = 0x08;

struct ScreenDescriptor {
  uint8_t bytes[768];
  unsigned length;
};

constexpr ScreenDescriptor makeScreenDescriptor(int32_t physW = kScreenPhysW, int32_t physH = kScreenPhysH)
{
  ScreenDescriptor d = {};
  unsigned n = 0;
  auto item = [&](uint8_t tag, int32_t value, unsigned size) {
    d.bytes[n++] = uint8_t(tag | size);
    for (unsigned i = 0; i < size; ++i) d.bytes[n++] = uint8_t(uint32_t(value) >> (8 * i));
  };
  item(0x04, kPageDigitizer, 1); item(0x08, kUsageTouchScreen, 1);
  item(0xa0, 0x01, 1);
  item(0x84, kScreenReportId, 1);
  for (unsigned s = 0; s < kScreenSlots; ++s) {
    item(0x04, kPageDigitizer, 1); item(0x08, kUsageFinger, 1);
    item(0xa0, 0x02, 1);
    item(0x64, 0, 1); item(0x54, 0, 1);
    item(0x34, 0, 1); item(0x44, 0, 1);
    item(0x08, kUsageTipSwitch, 1); item(0x08, kUsageInRange, 1);
    item(0x08, kUsageTouchValid, 1); item(0x08, kUsageUntouch, 1);
    item(0x14, 0, 1); item(0x24, 1, 1);
    item(0x74, 1, 1); item(0x94, 4, 1); item(0x80, 0x02, 1);
    item(0x94, 4, 1); item(0x80, 0x03, 1);
    item(0x08, kUsageContactId, 1);
    item(0x24, 255, 2);
    item(0x74, 8, 1); item(0x94, 1, 1); item(0x80, 0x02, 1);
    item(0x04, kPageGenericDesktop, 1);
    item(0x24, kScreenMax, 2);
    item(0x64, 0x11, 1); item(0x54, 0x0e, 1);
    item(0x74, 16, 1); item(0x94, 1, 1);
    item(0x44, physW, 2); item(0x08, kUsageX, 1);
    item(0x80, 0x02, 1);
    item(0x44, physH, 2); item(0x08, kUsageY, 1);
    item(0x80, 0x02, 1);
    d.bytes[n++] = 0xc0;
  }
  d.bytes[n++] = 0xc0;
  d.length = n;
  return d;
}

constexpr ScreenDescriptor kScreenDescriptor = makeScreenDescriptor();
static_assert(kScreenDescriptor.length < sizeof kScreenDescriptor.bytes, "descriptor buffer");

struct ScreenSlot {
  uint8_t flags;
  uint8_t contact;
  uint16_t x, y;
};

inline uint16_t screenScale(int32_t v, int32_t size)
{
  if (size < 2) return 0;
  if (v < 0) v = 0;
  if (v > size - 1) v = size - 1;
  return uint16_t(int64_t(v) * kScreenMax / (size - 1));
}

inline bool screenUuidValid(const char *u)
{
  if (!u) return false;
  for (unsigned i = 0; i < 36; ++i) {
    const char c = u[i];
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (c != '-') return false;
    } else if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return u[36] == 0;
}

inline unsigned screenReport(const ScreenSlot slots[kScreenSlots], uint8_t out[kScreenReportBytes])
{
  out[0] = kScreenReportId;
  for (unsigned s = 0; s < kScreenSlots; ++s) {
    uint8_t *p = out + 1 + s * kScreenSlotBytes;
    p[0] = uint8_t(slots[s].flags & 0x0f);
    p[1] = slots[s].contact;
    p[2] = uint8_t(slots[s].x);
    p[3] = uint8_t(slots[s].x >> 8);
    p[4] = uint8_t(slots[s].y);
    p[5] = uint8_t(slots[s].y >> 8);
  }
  return kScreenReportBytes;
}

struct NativeContact {
  uint8_t id;
  bool palm;
  int32_t x, y;
};

enum class NativeSlotState : uint8_t { free, touching, lifting };
struct NativeSlotRec {
  NativeSlotState state = NativeSlotState::free;
  uint8_t track = 0;
  uint16_t x = 0, y = 0;
};

enum class NativeNoteKind : uint8_t { down, up, cancel, palm, full };
struct NativeNote {
  NativeNoteKind kind;
  uint8_t slot, track;
  uint16_t x, y;
};

struct NativeRouter {
  NativeSlotRec slot[kScreenSlots];
  bool blocked = false;
  uint32_t reports = 0, downs = 0, ups = 0, cancels = 0, palms = 0, full = 0, maxFingers = 0;
};

constexpr unsigned kNativeMaxReports = 2, kNativeMaxNotes = 3 * kScreenSlots;
struct NativeOut {
  unsigned count = 0;
  uint8_t report[kNativeMaxReports][kScreenReportBytes];
  unsigned noteCount = 0;
  NativeNote notes[kNativeMaxNotes];
};

inline void nativeReset(NativeRouter &r)
{
  r = NativeRouter{};
}

inline bool nativeIdle(const NativeRouter &r)
{
  if (r.blocked) return false;
  for (const NativeSlotRec &s : r.slot)
    if (s.state == NativeSlotState::touching) return false;
  return true;
}

namespace detail {
inline void nativeNote(NativeOut &o, NativeNoteKind k, unsigned slot, const NativeSlotRec &s)
{
  if (o.noteCount < kNativeMaxNotes) o.notes[o.noteCount++] = NativeNote{k, uint8_t(slot), s.track, s.x, s.y};
}
inline void nativeEmit(NativeRouter &r, NativeOut &o, const ScreenSlot slots[kScreenSlots])
{
  if (o.count >= kNativeMaxReports) return;
  screenReport(slots, o.report[o.count++]);
  ++r.reports;
}
inline void nativeCancelAll(NativeRouter &r, NativeOut &o)
{
  ScreenSlot a[kScreenSlots] = {}, b[kScreenSlots] = {};
  bool any = false;
  for (unsigned s = 0; s < kScreenSlots; ++s) {
    NativeSlotRec &k = r.slot[s];
    if (k.state != NativeSlotState::touching) continue;
    any = true;
    a[s] = ScreenSlot{uint8_t(kSlotTip | kSlotInRange | kSlotValid | kSlotUntouch), uint8_t(s + 1), k.x, k.y};
    b[s] = ScreenSlot{uint8_t(kSlotValid), uint8_t(s + 1), k.x, k.y};
    nativeNote(o, NativeNoteKind::cancel, s, k);
  }
  for (NativeSlotRec &k : r.slot) k = NativeSlotRec{};
  if (!any) return;
  ++r.cancels;
  nativeEmit(r, o, a);
  nativeEmit(r, o, b);
}
}  // namespace detail

inline void nativeCancel(NativeRouter &r, NativeOut &o)
{
  o = NativeOut{};
  detail::nativeCancelAll(r, o);
  r.blocked = false;
}

inline void nativeHold(NativeRouter &r, unsigned n, NativeOut &o)
{
  o = NativeOut{};
  detail::nativeCancelAll(r, o);
  r.blocked = n > 0;
}

inline void nativeUpdate(NativeRouter &r, const NativeContact *c, unsigned n, int32_t panelW, int32_t panelH,
                         NativeOut &o)
{
  o = NativeOut{};
  for (NativeSlotRec &k : r.slot)
    if (k.state == NativeSlotState::lifting) k = NativeSlotRec{};
  if (r.blocked) {
    if (n == 0) r.blocked = false;
    return;
  }
  for (unsigned i = 0; i < n; ++i) {
    if (!c[i].palm) continue;
    for (const NativeSlotRec &k : r.slot)
      if (k.state == NativeSlotState::touching && k.track == c[i].id) {
        ++r.palms;
        NativeSlotRec tmp = k;
        detail::nativeNote(o, NativeNoteKind::palm, unsigned(&k - r.slot), tmp);
        detail::nativeCancelAll(r, o);
        r.blocked = n > 0;
        return;
      }
  }
  auto pos = [&](const NativeContact &k, uint16_t &x, uint16_t &y) {
    x = screenScale(k.x, panelW);
    y = screenScale(k.y, panelH);
  };
  ScreenSlot out[kScreenSlots] = {};
  bool send = false;
  for (unsigned s = 0; s < kScreenSlots; ++s) {
    NativeSlotRec &k = r.slot[s];
    if (k.state != NativeSlotState::touching) continue;
    const NativeContact *found = nullptr;
    for (unsigned i = 0; i < n && !found; ++i)
      if (!c[i].palm && c[i].id == k.track) found = &c[i];
    send = true;
    if (found) {
      pos(*found, k.x, k.y);
      out[s] = ScreenSlot{uint8_t(kSlotTip | kSlotInRange | kSlotValid), uint8_t(s + 1), k.x, k.y};
    } else {
      out[s] = ScreenSlot{uint8_t(kSlotValid), uint8_t(s + 1), k.x, k.y};
      k.state = NativeSlotState::lifting;
      ++r.ups;
      detail::nativeNote(o, NativeNoteKind::up, s, k);
    }
  }
  for (unsigned i = 0; i < n; ++i) {
    if (c[i].palm) continue;
    bool known = false;
    for (const NativeSlotRec &k : r.slot) known = known || (k.state != NativeSlotState::free && k.track == c[i].id);
    if (known) continue;
    unsigned s = 0;
    while (s < kScreenSlots && r.slot[s].state != NativeSlotState::free) ++s;
    if (s == kScreenSlots) {
      ++r.full;
      if (o.noteCount < kNativeMaxNotes) o.notes[o.noteCount++] = NativeNote{NativeNoteKind::full, 0xff, c[i].id, 0, 0};
      continue;
    }
    NativeSlotRec &k = r.slot[s];
    k.state = NativeSlotState::touching;
    k.track = c[i].id;
    pos(c[i], k.x, k.y);
    out[s] = ScreenSlot{uint8_t(kSlotTip | kSlotInRange | kSlotValid), uint8_t(s + 1), k.x, k.y};
    send = true;
    ++r.downs;
    detail::nativeNote(o, NativeNoteKind::down, s, k);
  }
  unsigned touching = 0;
  for (const NativeSlotRec &k : r.slot) touching += k.state == NativeSlotState::touching;
  if (touching > r.maxFingers) r.maxFingers = touching;
  if (send) detail::nativeEmit(r, o, out);
}

}  // namespace muyutouch
#endif
