#!/usr/bin/env python3
"""
Repack an Android boot image keeping the original v1 header.

The v0-only packer dropped recovery_dtbo and header flags, which made the
bootloader hand the kernel no panel/UFS DT overlay (black screen, no block
devices). This keeps the original header bytes and only patches the sizes.
"""
import struct
import sys
import os


def align(n, page):
    return ((n + page - 1) // page) * page


def pack_boot_image(original_img, kernel_path, ramdisk_path, output_path):
    with open(original_img, 'rb') as f:
        orig = f.read()

    if orig[0:8] != b'ANDROID!':
        raise SystemExit("not an Android boot image")

    page_size = struct.unpack_from('<I', orig, 36)[0]
    header_version = struct.unpack_from('<I', orig, 0x28)[0]
    rdtbo_size = struct.unpack_from('<I', orig, 0x660)[0]
    rdtbo_off = struct.unpack_from('<Q', orig, 0x664)[0]

    with open(kernel_path, 'rb') as f:
        kernel = f.read()
    with open(ramdisk_path, 'rb') as f:
        ramdisk = f.read()

    dtbo = b''
    if rdtbo_size and rdtbo_off:
        dtbo = orig[rdtbo_off:rdtbo_off + rdtbo_size]

    # Header page is kept byte for byte; only kernel/ramdisk sizes change.
    header = bytearray(orig[:page_size])
    struct.pack_into('<I', header, 8, len(kernel))
    struct.pack_into('<I', header, 16, len(ramdisk))

    kernel_off = page_size
    ramdisk_off = kernel_off + align(len(kernel), page_size)
    new_dtbo_off = ramdisk_off + align(len(ramdisk), page_size)

    if dtbo:
        struct.pack_into('<I', header, 0x660, len(dtbo))
        struct.pack_into('<Q', header, 0x664, new_dtbo_off)

    with open(output_path, 'wb') as f:
        f.write(header)
        f.write(kernel)
        f.write(b'\x00' * (align(len(kernel), page_size) - len(kernel)))
        f.write(ramdisk)
        f.write(b'\x00' * (align(len(ramdisk), page_size) - len(ramdisk)))
        if dtbo:
            f.write(dtbo)
            f.write(b'\x00' * (align(len(dtbo), page_size) - len(dtbo)))

    total = os.path.getsize(output_path)
    print(f"header v{header_version} page={page_size} "
          f"kernel={len(kernel)} ramdisk={len(ramdisk)} dtbo={len(dtbo)}")
    print(f"Output: {output_path} ({total} bytes, {total / 1024 / 1024:.1f} MB)")
    print(f"Partition limit: 128 MB - {'OK' if total <= 128 * 1024 * 1024 else 'TOO LARGE!'}")


if __name__ == '__main__':
    if len(sys.argv) < 5:
        raise SystemExit("usage: pack_bootimg.py <original.img> <kernel> <ramdisk> <output>")
    pack_boot_image(sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4])
