#!/usr/bin/env bash
# Build a boot-partition BootMenu image from an original Android boot image.
#
# Usage: build_boot_menu_image.sh <boot_orig.img> <bootmenu_bin> <out.img> [stage_dir]
#
# The original image supplies the kernel and header geometry. Its ramdisk is
# replaced by: bootmenu binary, /init wrapper (init_wrapper.c), stage defaults,
# and the original /init renamed to /init.real.
set -euo pipefail

if [ $# -lt 3 ]; then
    echo "usage: $0 <boot_orig.img> <bootmenu_bin> <out.img> [stage_dir]" >&2
    exit 2
fi

HERE=$(cd "$(dirname "$0")" && pwd)
BOOT_ORIG=$1
MENU=$2
OUT=$3
STAGE=${4:-$HERE/stage}

# Everything below runs from the build dir, so pin absolute paths first.
BOOT_ORIG=$(realpath "$BOOT_ORIG")
MENU=$(realpath "$MENU")
STAGE=$(realpath "$STAGE")
OUT=$(realpath -m "$OUT")

[ -f "$BOOT_ORIG" ] || { echo "missing boot image: $BOOT_ORIG" >&2; exit 1; }
[ -f "$MENU" ]  || { echo "missing bootmenu binary: $MENU" >&2; exit 1; }
[ -d "$STAGE" ] || { echo "missing stage dir: $STAGE" >&2; exit 1; }

for t in aarch64-linux-gnu-gcc cpio python3; do
    command -v "$t" >/dev/null 2>&1 || { echo "required tool not found: $t" >&2; exit 1; }
done

BUILD=$(mktemp -d "${TMPDIR:-/tmp}/bmbuild.XXXXXX")
trap 'rm -rf "$BUILD"' EXIT
mkdir -p "$BUILD/rd"

export BUILD BOOT_ORIG MENU STAGE OUT
export WRAPPER_SRC="$HERE/init_wrapper.c"

echo "== unpack $BOOT_ORIG"
python3 - <<'PY'
import os, struct
orig = os.environ["BOOT_ORIG"]
build = os.environ["BUILD"]
with open(orig, "rb") as f:
    data = f.read()
page = struct.unpack_from("<I", data, 36)[0]
ks = struct.unpack_from("<I", data, 8)[0]
rs = struct.unpack_from("<I", data, 16)[0]
rd_off = page + ((ks + page - 1) // page) * page
with open(os.path.join(build, "header.bin"), "wb") as f:
    f.write(data[:page])
with open(os.path.join(build, "kernel"), "wb") as f:
    f.write(data[page:page + ks])
with open(os.path.join(build, "ramdisk.orig"), "wb") as f:
    f.write(data[rd_off:rd_off + rs])
print("page", page, "kernel", ks, "ramdisk", rs, "ramdisk_off", rd_off)
PY

echo "== decompress ramdisk (legacy lz4)"
python3 - <<'PY'
import ctypes, os, struct
build = os.environ["BUILD"]
src = os.path.join(build, "ramdisk.orig")
with open(src, "rb") as f:
    data = f.read()
assert data[:4] == bytes.fromhex("02214c18"), "ramdisk is not legacy lz4: " + data[:4].hex()
lib = ctypes.CDLL("liblz4.so.1")
lib.LZ4_decompress_safe.argtypes = [ctypes.c_char_p, ctypes.c_char_p, ctypes.c_int, ctypes.c_int]
lib.LZ4_decompress_safe.restype = ctypes.c_int
out = bytearray()
i = 4
while True:
    if i + 4 > len(data):
        break
    n = struct.unpack_from("<I", data, i)[0]
    i += 4
    if n == 0:
        break
    chunk = data[i:i + n]
    i += n
    buf = ctypes.create_string_buffer(32 * 1024 * 1024)
    r = lib.LZ4_decompress_safe(chunk, buf, len(chunk), 32 * 1024 * 1024)
    assert r >= 0, "lz4 block failed"
    out += buf.raw[:r]
with open(os.path.join(build, "ramdisk.cpio"), "wb") as f:
    f.write(out)
print("cpio bytes", len(out))
PY

echo "== unpack cpio"
cd "$BUILD/rd"
cpio -idmu --quiet < "$BUILD/ramdisk.cpio"

echo "== stage payload"
mv init init.real
cp "$MENU" bootmenu
chmod 755 bootmenu init.real
mkdir -p stage
cp -r "$STAGE/." stage/
ls -l bootmenu init.real stage/file.txt

echo "== build init wrapper"
aarch64-linux-gnu-gcc -static -O2 -s -o "$BUILD/rd/init" "$WRAPPER_SRC"
ls -l "$BUILD/rd/init"

echo "== repack cpio"
cd "$BUILD/rd"
find . | cpio -o -H newc --owner 0:0 2>/dev/null > "$BUILD/ramdisk_new.cpio"

echo "== compress ramdisk (lz4 legacy blocks)"
python3 - <<'PY'
import os, struct, sys
build = os.environ["BUILD"]
with open(os.path.join(build, "ramdisk_new.cpio"), "rb") as f:
    data = f.read()

def literal_block(chunk):
    # One LZ4 sequence with literals only: valid, no matches. The kernel's
    # legacy decoder (lib/decompress_unlz4.c) reads "<u32 len><block>" and
    # rejects real LZ4 frames, so plain literal blocks are enough.
    n = len(chunk)
    out = bytearray()
    if n < 15:
        out.append(n << 4)
    else:
        out.append(0xF0)
        rem = n - 15
        while rem >= 255:
            out.append(255)
            rem -= 255
        out.append(rem)
    out += chunk
    return bytes(out)

out = bytearray(bytes.fromhex("02214c18"))
for i in range(0, len(data), 4 * 1024 * 1024):
    blk = literal_block(data[i:i + 4 * 1024 * 1024])
    out += struct.pack("<I", len(blk))
    out += blk
out += b"\x00\x00\x00\x00"
with open(os.path.join(build, "ramdisk.lz4"), "wb") as f:
    f.write(out)
print("ramdisk lz4", len(out))
PY

echo "== assemble boot image"
python3 - <<'PY'
import os, struct
build = os.environ["BUILD"]
out = os.environ["OUT"]
with open(os.path.join(build, "header.bin"), "rb") as f:
    hdr = bytearray(f.read())
with open(os.path.join(build, "kernel"), "rb") as f:
    kernel = f.read()
with open(os.path.join(build, "ramdisk.lz4"), "rb") as f:
    rd = f.read()
page = struct.unpack_from("<I", hdr, 36)[0]
rd_off = page + ((len(kernel) + page - 1) // page) * page
struct.pack_into("<I", hdr, 16, len(rd))
buf = bytearray(hdr) + bytearray(kernel)
buf += b"\x00" * (rd_off - len(buf))
buf += rd
buf += b"\x00" * ((-len(buf)) % page)
with open(out, "wb") as f:
    f.write(buf)
print("boot image", len(buf), "bytes, ramdisk_off", rd_off, "ramdisk", len(rd))
PY

md5sum "$OUT"
