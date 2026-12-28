#!/usr/bin/env bash
# Build the macOS 27.3 (26C5035r) kernel for Xiaomi Pad 7 Pro (muyu).
#
# Required environment:
#   UNIXNU_CORE   path to the UniXNU framework checkout (default: ../UniXNU)
#   UNIXNU_OUT    output directory used by unixnu (default: ../out-macos)
#   XNU source is fetched by unixnu from unixnu.lock automatically (needs network
#   for the Apple IPSW + GitHub sources on the first run).
#
# Usage:
#   UNIXNU_CORE=../UniXNU ./scripts/macos/build-kernel.sh
set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
DEVICE=$(cd "$HERE/../.." && pwd)
UNIXNU_CORE=${UNIXNU_CORE:-$DEVICE/../UniXNU}
UNIXNU_OUT=${UNIXNU_OUT:-$DEVICE/../out-macos}
OS=${UNIXNU_OS:-macos-27.3-26C5035r}

if [ ! -x "$UNIXNU_CORE/unixnu" ]; then
  echo "UNIXNU_CORE ($UNIXNU_CORE) is not a UniXNU checkout (missing ./unixnu)" >&2
  exit 1
fi

if [ -z "${MUYU_LLVM_OBJCOPY:-}" ]; then
  MUYU_LLVM_OBJCOPY=$(command -v llvm-objcopy || true)
  [ -n "$MUYU_LLVM_OBJCOPY" ] || MUYU_LLVM_OBJCOPY=$(xcrun -f llvm-objcopy 2>/dev/null || true)
  export MUYU_LLVM_OBJCOPY
fi
[ -x "$MUYU_LLVM_OBJCOPY" ] || { echo "missing llvm-objcopy (set MUYU_LLVM_OBJCOPY)" >&2; exit 1; }

export XNU_SOURCE_STORAGE_TABLES=${XNU_SOURCE_STORAGE_TABLES:-userdata}
if [ -n "${ATH12K_WIFI_DIR:-}" ]; then export ATH12K_WIFI_DIR; else unset ATH12K_WIFI_DIR || true; fi

argument_list=(
  --os "$OS"
  -D "$DEVICE"
  --out "$UNIXNU_OUT"
  --local-module "driver:ArmDTPlatform=$DEVICE/drivers/ArmDTPlatform"
  --local-module "driver:GopFramebuffer=$DEVICE/drivers/GopFramebuffer"
  --local-module "driver:Adreno740=$DEVICE/drivers/Adreno740"
  --local-module "driver:AdrenoMetal=$DEVICE/drivers/AdrenoMetal"
  --local-module "driver:AppleKeyStoreState=$DEVICE/drivers/AppleKeyStoreState"
  --local-module "kit:Sm8550Platform=$DEVICE/kits/Sm8550Platform"
  --local-module "kit:Sm7675Platform=$DEVICE/kits/Sm7675Platform"
)
if [ -d "$DEVICE/drivers/Ath12kWifi" ]; then
  argument_list+=(--local-module "driver:Ath12kWifi=$DEVICE/drivers/Ath12kWifi")
fi

cd "$UNIXNU_CORE"
./unixnu build kernel "${argument_list[@]}"
echo "kernel: $UNIXNU_OUT/muyu/$OS/muyu_macos_4k/kernel/kernel.macho"
