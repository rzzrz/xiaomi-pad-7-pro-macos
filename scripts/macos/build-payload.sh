#!/usr/bin/env bash
# Build the macOS payload (256 MiB FAT UNXNFAT1 image + packed form) from a built kernel.
#
# Required environment:
#   UNIXNU_CORE            UniXNU framework checkout
#   UNIXNU_OUT             output directory used by build-kernel.sh
#   UNIXNU_DATA_RAMDISK    path to the Data seed (.dbr), built by build-data-seed or
#                          supplied locally (never commit it)
#   UNIQUE_CHIP_ID         63-bit hex platform seed matching the Data seed
#   UNIXNU_GPU_PLUGIN_DIR  directory containing the built NativeAdrenoMetalV2 macOS bundle
#                          (see docs/BUILD.md; can be built from UniXNUMain's
#                          scripts/build-native-metal-macos27.py)
#
# Optional:
#   UNIXNU_KERNEL          kernel.macho path (default: <out>/muyu/<os>/muyu_macos_4k/kernel/kernel.macho)
#   ADRENO_BUNDLE_NAME     default NativeAdrenoMetalV2.bundle
set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
DEVICE=$(cd "$HERE/../.." && pwd)
UNIXNU_CORE=${UNIXNU_CORE:-$DEVICE/../UniXNU}
UNIXNU_OUT=${UNIXNU_OUT:-$DEVICE/../out-macos}
OS=${UNIXNU_OS:-macos-27.3-26C5035r}
KERNEL=${UNIXNU_KERNEL:-$UNIXNU_OUT/muyu/$OS/muyu_macos_4k/kernel/kernel.macho}
DATA_RAMDISK=${UNIXNU_DATA_RAMDISK:?set UNIXNU_DATA_RAMDISK to the Data seed .dbr}
UNIQUE_CHIP_ID=${UNIQUE_CHIP_ID:?set UNIQUE_CHIP_ID to the 63-bit hex platform seed}
GPU_PLUGIN=${UNIXNU_GPU_PLUGIN_DIR:?set UNIXNU_GPU_PLUGIN_DIR to the built NativeMetal bundle directory}
ADRENO_BUNDLE_NAME=${ADRENO_BUNDLE_NAME:-NativeAdrenoMetalV2.bundle}

[ -x "$UNIXNU_CORE/unixnu" ] || { echo "bad UNIXNU_CORE: $UNIXNU_CORE" >&2; exit 1; }
[ -f "$KERNEL" ] || { echo "missing kernel: $KERNEL (run build-kernel.sh)" >&2; exit 1; }
[ -f "${KERNEL%.macho}.json" ] || { echo "missing kernel sidecar: ${KERNEL%.macho}.json" >&2; exit 1; }
[ -f "$DATA_RAMDISK" ] || { echo "missing DATA_RAMDISK: $DATA_RAMDISK" >&2; exit 1; }
[ -d "$GPU_PLUGIN" ] || { echo "missing GPU_PLUGIN: $GPU_PLUGIN" >&2; exit 1; }

export XNU_SOURCE_STORAGE_TABLES=${XNU_SOURCE_STORAGE_TABLES:-userdata}
export MUYU_LLVM_OBJCOPY=${MUYU_LLVM_OBJCOPY:-$(command -v llvm-objcopy || xcrun -f llvm-objcopy)}
export UNIXNU_GPU_PLUGIN_DIR=$GPU_PLUGIN
export ADRENO_BUNDLE_NAME

cd "$UNIXNU_CORE"
./unixnu build payload --os "$OS" -D "$DEVICE" --out "$UNIXNU_OUT" \
  --kernel "$KERNEL" --unique-chip-id "$UNIQUE_CHIP_ID" --data-ramdisk "$DATA_RAMDISK"
echo "payload: $UNIXNU_OUT/muyu/$OS/muyu_macos_4k/payload/payload.img"
