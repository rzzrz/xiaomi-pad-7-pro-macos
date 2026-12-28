#!/usr/bin/env bash
# Compose a RAM-boot StageA v0 image:
#   base v0 boot template (BootShim + UEFI FD + DTB tail)
#   + fresh packed payload ramdisk
#   + current UEFI FD
#
# Required environment:
#   UNIXNU_CORE       UniXNU framework checkout (for scripts/unixnu/ramdisk.py)
#   UNIXNU_OUT        build output directory (default: ../out-macos)
#   UNIXNU_BASE_V0    base Android v0 boot image with the Muyu BootShim/UEFI/DTB field
#   UNIXNU_FD         built Mu-Silicium UEFI FD (exactly 3 MiB)
#   MU_BASECORE       path to Mu-Silicium's Mu_Basecore directory
# Optional:
#   UNIXNU_PAYLOAD_PACKED  payload packed image (default: <out>/.../payload/payload.packed;
#                          re-packed from payload.img if absent)
#   UNIXNU_STAGEA_OUT      output image path
set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
DEVICE=$(cd "$HERE/../.." && pwd)
UNIXNU_CORE=${UNIXNU_CORE:-$DEVICE/../UniXNU}
UNIXNU_OUT=${UNIXNU_OUT:-$DEVICE/../out-macos}
OS=${UNIXNU_OS:-macos-27.3-26C5035r}
RUN_DIR=${UNIXNU_RUN_DIR:-$UNIXNU_OUT/muyu/$OS/muyu_macos_4k}
PAYLOAD_IMG=${UNIXNU_PAYLOAD_IMG:-$RUN_DIR/payload/payload.img}
BASE_V0=${UNIXNU_BASE_V0:?set UNIXNU_BASE_V0 to the base v0 boot image}
FD=${UNIXNU_FD:?set UNIXNU_FD to the built 3 MiB UEFI FD}
MU_BASECORE=${MU_BASECORE:?set MU_BASECORE to Mu-Silicium/Mu_Basecore}
OUT=${UNIXNU_STAGEA_OUT:-$UNIXNU_OUT/stagea/muyu-macos-stageA.img}

[ -f "$PAYLOAD_IMG" ] || { echo "missing payload: $PAYLOAD_IMG" >&2; exit 1; }
[ -f "$BASE_V0" ] || { echo "missing base v0 image: $BASE_V0" >&2; exit 1; }
[ -f "$FD" ] || { echo "missing UEFI FD: $FD" >&2; exit 1; }
[ -d "$MU_BASECORE" ] || { echo "missing MU_BASECORE: $MU_BASECORE" >&2; exit 1; }

mkdir -p "$(dirname "$OUT")"
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
PACKED=${UNIXNU_PAYLOAD_PACKED:-$WORK/payload.packed}
if [ -z "${UNIXNU_PAYLOAD_PACKED:-}" ] || [ ! -f "$PACKED" ]; then
  PYTHONPATH="$UNIXNU_CORE/scripts" python3 - "$PAYLOAD_IMG" "$PACKED" "$MU_BASECORE" <<'PY'
import sys
from pathlib import Path
from unixnu import ramdisk
ramdisk.encode(Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3]))
PY
fi
[ -f "$PACKED" ] || { echo "missing packed payload: $PACKED" >&2; exit 1; }

python3 "$HERE/repack-v0-flex.py" "$BASE_V0" "$PACKED" "$WORK/swapped.img" >/dev/null
python3 "$HERE/compose-muyu-v0-uefi.py" "$WORK/swapped.img" "$FD" "$OUT" > "$OUT.json"
shasum -a 256 "$OUT"
echo "stageA: $OUT"
