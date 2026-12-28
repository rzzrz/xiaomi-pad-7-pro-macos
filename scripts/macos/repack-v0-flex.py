#!/usr/bin/env python3
"""Swap the payload inside an Android v0 boot image, any payload size.

Header + BootShim/UEFI field are kept; the payload (ramdisk section) is
replaced wholesale and the v0 header's ramdisk size + image id are recomputed.
The output total size changes with the payload (the stock ABL accepts the
larger/smaller v0 image; fixed geometry fields are untouched).

Usage:
    repack-v0-flex.py <base-v0-boot.img> <payload-packed> <output.img>

The base image must be an Android v0 boot image whose kernel field is
gzip(BootShim + 3 MiB UEFI FD) + appended DTB (the Muyu v0 template).
"""
import hashlib
import struct
import sys
import zlib

PAGE = 4096


def align(value, boundary):
    return (value + boundary - 1) // boundary * boundary


def image_id(field, payload):
    digest = hashlib.sha1()
    for part in (field, payload, b''):
        digest.update(part)
        digest.update(struct.pack('<I', len(part)))
    return digest.digest()


def split_boot(data):
    if len(data) < PAGE or data[:8] != b'ANDROID!':
        raise SystemExit('expected an Android boot image')
    ksize, kaddr, rsize, raddr, second, saddr, tags, page, version, _ = struct.unpack_from('<10I', data, 8)
    if (kaddr, raddr, second, saddr, tags, page, version) != (
            0x8000, 0x1000000, 0, 0, 0x1e00000, PAGE, 0):
        raise SystemExit('unexpected Android v0 boot geometry')
    start = PAGE + align(ksize, PAGE)
    end = start + rsize
    if end > len(data) or any(data[end:]):
        raise SystemExit('truncated payload or nonzero trailing image data')
    field, payload = data[PAGE:PAGE + ksize], data[start:end]
    if data[576:596] != image_id(field, payload):
        raise SystemExit('Android v0 image ID mismatch')
    inflater = zlib.decompressobj(16 + zlib.MAX_WBITS)
    expanded = inflater.decompress(field) + inflater.flush()
    if not inflater.eof or len(expanded) != 112 + 0x300000:
        raise SystemExit('unexpected BootShim/UEFI layout')
    if not inflater.unused_data.startswith(b'\xd0\x0d\xfe\xed'):
        raise SystemExit('missing appended device tree')
    return {'header': data[:PAGE], 'field': field, 'payload': payload,
            'shim': expanded[:112], 'fd': expanded[112:], 'tail': inflater.unused_data}


def main():
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    base_path, payload_path, out_path = sys.argv[1:4]
    base = open(base_path, 'rb').read()
    old = split_boot(base)
    payload = open(payload_path, 'rb').read()
    start = PAGE + align(len(old['field']), PAGE)
    header = bytearray(base[:PAGE])
    struct.pack_into('<I', header, 8, len(old['field']))
    struct.pack_into('<I', header, 16, len(payload))
    struct.pack_into('<20s', header, 576, image_id(old['field'], payload))
    img = bytes(header) + base[PAGE:start] + payload
    split_boot(img)
    open(out_path, 'wb').write(img)
    print('wrote', out_path, len(img), hashlib.sha256(img).hexdigest())


if __name__ == '__main__':
    main()
