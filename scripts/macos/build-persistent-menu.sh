#!/usr/bin/env bash
# Build the persistent-boot images from a normal macOS payload:
#   menu-payload.img/.packed  (payload with unixnu.toml: timeout=5, menu entries,
#                              args + log-reserve=0 for the GPT layout)
#   menu-boot-v4.img          (96 MiB boot partition: BootShim + UEFI FD + DTB tail + payload)
#   menu-vendor_boot-v4.img   (96 MiB vendor_boot: payload packed as the platform ramdisk fragment)
#
# Required environment:
#   UNIXNU_CORE        UniXNU framework checkout (scripts/unixnu/ramdisk.py)
#   UNIXNU_OUT         build output directory (default ../out-macos)
#   MU_BASECORE        Mu-Silicium/Mu_Basecore
#   AVBTOOL            path to AOSP avbtool.py (e.g. tools/build-support/avbtool.py from a
#                      OnePlus/Android tree, or https://android.googlesource.com/platform/external/avb)
#   MKBOOTIMG          path to AOSP mkbootimg.py (Mu-Silicium/Resources/Scripts/mkbootimg.py)
#   STOCK_BOOT         stock boot.img (96 MiB, for AVB properties/os_version)
#   STOCK_VENDOR_BOOT  stock vendor_boot.img (96 MiB, v4, for DTB/bootconfig/AVB properties)
#   BASE_V4            base Android v4 boot image containing the Muyu BootShim+FD+DTB field
#                      (e.g. menu-r33-boot-v4.img or a template from Releases)
#   UNIXNU_FD          built 3 MiB Mu-Silicium UEFI FD
# Optional:
#   OUT_DIR            output directory (default <out>/persistent)
set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
DEVICE=$(cd "$HERE/../.." && pwd)
UNIXNU_CORE=${UNIXNU_CORE:-$DEVICE/../UniXNU}
UNIXNU_OUT=${UNIXNU_OUT:-$DEVICE/../out-macos}
OS=${UNIXNU_OS:-macos-27.3-26C5035r}
RUN_DIR=${UNIXNU_RUN_DIR:-$UNIXNU_OUT/muyu/$OS/muyu_macos_4k}
PAYLOAD_IMG=${UNIXNU_PAYLOAD_IMG:-$RUN_DIR/payload/payload.img}
OUT_DIR=${OUT_DIR:-$UNIXNU_OUT/persistent}
MU_BASECORE=${MU_BASECORE:?set MU_BASECORE to Mu-Silicium/Mu_Basecore}
AVBTOOL=${AVBTOOL:?set AVBTOOL to avbtool.py}
MKBOOTIMG=${MKBOOTIMG:?set MKBOOTIMG to mkbootimg.py}
STOCK_BOOT=${STOCK_BOOT:?set STOCK_BOOT to stock boot.img}
STOCK_VENDOR_BOOT=${STOCK_VENDOR_BOOT:?set STOCK_VENDOR_BOOT to stock vendor_boot.img}
BASE_V4=${BASE_V4:?set BASE_V4 to the base v4 boot image}
UNIXNU_FD=${UNIXNU_FD:?set UNIXNU_FD to the built 3 MiB UEFI FD}

[ -f "$PAYLOAD_IMG" ] || { echo "missing payload: $PAYLOAD_IMG" >&2; exit 1; }
[ -f "$STOCK_BOOT" ] && [ -f "$STOCK_VENDOR_BOOT" ] && [ -f "$BASE_V4" ] || { echo "missing stock/base input" >&2; exit 1; }
[ -f "$UNIXNU_FD" ] || { echo "missing UEFI FD" >&2; exit 1; }
mkdir -p "$OUT_DIR"
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

cp -f "$PAYLOAD_IMG" "$OUT_DIR/menu-payload.img"
mtype -i "$OUT_DIR/menu-payload.img" ::/EFI/UniXNU/unixnu.toml > "$WORK/old.toml" 2>/dev/null
python3 - "$WORK/old.toml" "$WORK/unixnu.toml" <<'PY'
import re, sys
old = open(sys.argv[1]).read()
m = re.search(r'^args = "([^"]*)"', old, re.M)
if not m:
    raise SystemExit('no args line in payload unixnu.toml')
toks = m.group(1).split()
for needed in ('memory-outside=0',):
    if needed not in toks:
        toks.append(needed)
if 'log-reserve=0' not in toks:
    toks.append('log-reserve=0')
args = ' '.join(toks)
if len(args.encode()) > 1000 and 'muyu-logo-status=0' in toks:
    toks.remove('muyu-logo-status=0')
    args = ' '.join(toks)
if len(args.encode()) > 1000:
    raise SystemExit(f'command line is {len(args.encode())} bytes; limit is 1000')
toml = f'''version = 1
[boot]
timeout = 5
default = "xnu"
[kits]
autoload = false
[[entry]]
id = "xnu"
title = "macOS 27.3 (muyu)"
type = "xnu"
path = "Payloads/kernel.macho"
initrd = "Payloads/scratch-data.img"
args = "{args}"
[[entry]]
id = "fastboot"
title = "Reboot to Fastboot"
type = "action"
action = "fastboot"
[[entry]]
id = "reset"
title = "Restart"
type = "action"
action = "reset"
[[entry]]
id = "shutdown"
title = "Power off"
type = "action"
action = "shutdown"
'''
open(sys.argv[2], 'w').write(toml)
print('menu args bytes', len(args.encode()))
PY
mcopy -o -i "$OUT_DIR/menu-payload.img" "$WORK/unixnu.toml" ::/EFI/UniXNU/unixnu.toml
cp -f "$WORK/unixnu.toml" "$OUT_DIR/unixnu-menu.toml"
PYTHONPATH="$UNIXNU_CORE/scripts" python3 - "$OUT_DIR/menu-payload.img" "$OUT_DIR/menu-payload.packed" "$MU_BASECORE" <<'PY'
import sys
from pathlib import Path
from unixnu import ramdisk
ramdisk.encode(Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3]))
PY

python3 "$HERE/build-menu-v4.py" --base-v4 "$BASE_V4" --fd "$UNIXNU_FD" \
  --payload-packed "$OUT_DIR/menu-payload.packed" --stock-boot "$STOCK_BOOT" \
  --avbtool "$AVBTOOL" --mkbootimg "$MKBOOTIMG" \
  --out "$OUT_DIR/menu-boot-v4.img" --out-json "$OUT_DIR/menu-boot-v4.json" >/dev/null
python3 "$HERE/build-vendor-fragments.py" --stock "$STOCK_VENDOR_BOOT" \
  --payload-packed "$OUT_DIR/menu-payload.packed" --avbtool "$AVBTOOL" \
  --out "$OUT_DIR/menu-vendor_boot-v4.img" --out-json "$OUT_DIR/menu-vendor_boot-v4.json" >/dev/null
shasum -a 256 "$OUT_DIR/menu-payload.packed" "$OUT_DIR/menu-boot-v4.img" "$OUT_DIR/menu-vendor_boot-v4.img"
echo "persistent images: $OUT_DIR"
