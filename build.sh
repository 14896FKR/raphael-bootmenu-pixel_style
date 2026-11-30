#!/usr/bin/env bash
#
# BootMenu for Redmi K20 Pro (raphael) - one-click build
#
# Builds a recovery.img (from an OrangeFox/TWRP recovery base) that hosts the
# BootMenu in the recovery partition. Normal boots go to the ROM in boot;
# rebooting into recovery shows the multi-boot menu.
#
# Usage:
#   ./build.sh <base_recovery.img> [output_recovery.img] [exit-on-adv]
#
#   exit-on-adv=1  the bottom card reads "exit menu" and leaves BootMenu
#   exit-on-adv=0  the bottom card reads "advanced options" and opens the
#                  power-action panel (default)
#
# Requirements (Debian/Ubuntu):
#   sudo apt-get install gcc-aarch64-linux-gnu cpio python3
#
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
SRC="$ROOT/src"
WORK="$ROOT/build"
OUT="$ROOT/out"

BASE_IMG="${1:-}"
FINAL_IMG="${2:-$OUT/recovery.img}"
EXIT_ON_ADV="${3:-0}"

if [ -z "$BASE_IMG" ] || [ ! -f "$BASE_IMG" ]; then
    echo "Usage: $0 <base_recovery.img> [output_recovery.img]"
    echo "  base_recovery.img  an OrangeFox/TWRP recovery image for raphael"
        echo "  exit-on-adv       1 = exit-menu card, 0 = advanced panel (default)"
    exit 1
fi

CROSS=aarch64-linux-gnu-gcc
if ! command -v "$CROSS" >/dev/null 2>&1; then
    echo "ERROR: $CROSS not found."
    echo "Install it with: sudo apt-get install gcc-aarch64-linux-gnu"
    exit 1
fi
if ! command -v cpio >/dev/null 2>&1; then
    echo "ERROR: cpio not found. Install with: sudo apt-get install cpio"
    exit 1
fi

rm -rf "$WORK"
mkdir -p "$WORK" "$OUT"

# 1. Compile the static aarch64 bootmenu binary
echo "==> [1/5] Compiling bootmenu"
"$CROSS" -static -O2 -s -DEXIT_ON_ADV="$EXIT_ON_ADV" -I "$SRC" -o "$WORK/bootmenu" "$SRC/bootmenu.c" "$SRC/stb_impl.c" -lm
echo "    exit-on-adv=$EXIT_ON_ADV"

# 2. Unpack the base recovery image (kernel + ramdisk)
echo "==> [2/5] Unpacking base image"
python3 "$SRC/unpack_bootimg.py" "$BASE_IMG" "$WORK/unpacked"

# 3. Extract the ramdisk cpio
echo "==> [3/5] Extracting ramdisk"
mkdir -p "$WORK/ramdisk"
( cd "$WORK/ramdisk" && zcat "$WORK/unpacked/ramdisk.cpio.gz" | cpio -idmu --quiet )

# 4. Inject bootmenu + wrapper and patch the recovery service
echo "==> [4/5] Injecting BootMenu into ramdisk"
cp "$SRC/bootmenu_wrapper.sh" "$WORK/bootmenu_wrapper.sh"
python3 "$SRC/inject.py" "$WORK/ramdisk" "$WORK/bootmenu" "$WORK/bootmenu_wrapper.sh"

# 5. Repack ramdisk (newc + gzip) and rebuild the boot image
echo "==> [5/5] Repacking boot image"
python3 "$SRC/repack_cpio.py" "$WORK/ramdisk" \
    "$WORK/unpacked/ramdisk_new.cpio" "$WORK/unpacked/ramdisk_new.cpio.gz"
python3 "$SRC/pack_bootimg.py" "$BASE_IMG" \
    "$WORK/unpacked/kernel" "$WORK/unpacked/ramdisk_new.cpio.gz" "$FINAL_IMG"

echo ""
echo "Done -> $FINAL_IMG"
echo "Flash it from recovery with: scripts/flash_bootmenu.sh"
