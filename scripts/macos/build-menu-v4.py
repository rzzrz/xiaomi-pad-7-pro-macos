#!/usr/bin/env python3
"""Build the persistent-boot v4 boot image: BootShim + new UEFI FD (gzip) + DTB tail,
UNXNFAT1 payload ramdisk, os_version 15.0.0/2026-07, sealed with AVB hash footer
(algorithm NONE, carrying the stock boot AVB properties)."""
import argparse, hashlib, json, os, struct, subprocess, sys, tempfile, zlib
from pathlib import Path

PAGE = 4096
BOOT_PARTITION_BYTES = 100663296
OS_VERSION = (15 << 25) | ((2026 - 2000) << 4) | 7
AVBTOOL = None
MKBOOTIMG = None


def align(v, a=PAGE):
    return (v + a - 1) // a * a


def parse_avb(data):
    if len(data) < 64 or data[-64:-60] != b'AVBf':
        return None
    magic, maj, mn, orig, voff, vsize = struct.unpack_from('>4sIIQQQ', data, len(data) - 64)
    if magic != b'AVBf':
        return None
    vb = data[voff:voff + vsize]
    if vb[:4] != b'AVB0':
        raise SystemExit('AVB footer has no AVB0 header')
    # vbmeta header after 4-byte tag: version(2I) auth_size(4) aux_size(8) alg(4)...
    # layout of AvbVBMetaImageHeader (big endian): 4s tag, 2I version, 4s? no:
    # tag[4], required_libavb_version_major u32, minor u32, auth_size u64, aux_size u64,
    # algorithm_type u32, hash_offset u64, hash_size u64, signature_offset u64, signature_size u64,
    # public_key_offset u64, public_key_size u64, public_key_metadata_offset u64, size u64,
    # descriptors_offset u64, descriptors_size u64, rollback_index u64, flags u32, rollback_index_location u32, release_string[48]
    p = 4
    maj_v, min_v, auth_size, aux_size = struct.unpack_from('>IIQQ', vb, p); p += 24
    alg = struct.unpack_from('>I', vb, p)[0]
    # skip to rollback_index: after alg 4 + 7 u64 fields? fields after alg:
    # hash_off, hash_sz, sig_off, sig_sz, pub_off, pub_sz, pubmeta_off, pubmeta_sz, desc_off, desc_sz = 10 u64 = 80
    p += 4 + 10 * 8
    rollback_index = struct.unpack_from('>Q', vb, p)[0]; p += 8
    flags = struct.unpack_from('>I', vb, p)[0]; p += 4
    rollback_loc = struct.unpack_from('>I', vb, p)[0]; p += 4
    p += 48  # release string
    # descriptors located at 256 + auth_size + desc_off? Need desc_off; re-read properly:
    desc_off = struct.unpack_from('>Q', vb, 4 + 8 + 8 + 8 + 8 + 8 + 8 + 8 + 8 + 8 + 8 + 8)[0]
    return dict(vbmeta=vb, algorithm=alg, rollback_index=rollback_index, flags=flags,
                rollback_index_location=rollback_loc,
                desc_off=struct.unpack_from('>Q', vb, 4 + 8 + 8 + 8 + 8 + 8 + 8 + 8 + 8 + 8 + 8)[0] if False else None,
                auth_size=auth_size, aux_size=aux_size, orig_size=orig)


def avb_props_from_stock_boot(path, avbtool):
    """Parse the stock boot vbmeta via avbtool info_image to copy properties."""
    data = Path(path).read_bytes()
    footer = data[-64:]
    magic, maj, mn, orig, voff, vsize = struct.unpack_from('>4sIIQQQ', footer, 0)
    vmf = '/tmp/stock-boot-vbmeta.img'
    Path(vmf).write_bytes(data[voff:voff + vsize])
    out = subprocess.check_output([sys.executable, avbtool, 'info_image', '--image', vmf], text=True)
    props = {}
    rollback = 0
    loc = 0
    flags = 0
    for line in out.splitlines():
        s = line.strip()
        if s.startswith('Prop: ') and ' -> ' in s:
            kv = s[len('Prop: '):].split(' -> ', 1)
            key, val = kv[0], kv[1].strip().strip("'")
            if key.startswith('com.android.build.boot.'):
                props[key] = val
        elif s.startswith('Rollback Index:'):
            rollback = int(s.split(':', 1)[1].strip())
        elif s.startswith('Rollback Index Location:'):
            loc = int(s.split(':', 1)[1].strip())
        elif s.startswith('Flags:'):
            flags = int(s.split(':', 1)[1].strip())
    return props, rollback, loc, flags


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--base-v4', required=True, help='menu-r33-boot-v4.img (provides shim+DTB tail)')
    ap.add_argument('--fd', required=True)
    ap.add_argument('--payload-packed', required=True)
    ap.add_argument('--stock-boot', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--out-json', required=True)
    ap.add_argument('--avbtool', default=os.environ.get('AVBTOOL', 'avbtool.py'), help='path to AOSP avbtool.py')
    ap.add_argument('--mkbootimg', default=os.environ.get('MKBOOTIMG', 'mkbootimg.py'), help='path to Android mkbootimg.py')
    a = ap.parse_args()
    avbtool, mkbootimg = a.avbtool, a.mkbootimg

    base = Path(a.base_v4).read_bytes()
    ksize, rsize, osv, hsize = struct.unpack_from('<4I', base, 8)
    if base[:8] != b'ANDROID!' or struct.unpack_from('<I', base, 40)[0] != 4 or hsize != 1584:
        raise SystemExit('base v4 image is not an Android v4 boot image')
    field = base[PAGE:PAGE + ksize]
    z = zlib.decompressobj(16 + zlib.MAX_WBITS)
    combined = z.decompress(field) + z.flush()
    tail = z.unused_data
    if not combined.endswith(b'\x00' * 0) or len(tail) < 40 or tail[:4] != b'\xd0\x0d\xfe\xed':
        raise SystemExit('base kernel field is not gzip(BootShim+FD)+FDT')
    old_fd_len = 3145728
    shim = combined[:-old_fd_len]
    if len(shim) != 112:
        raise SystemExit(f'unexpected BootShim length {len(shim)}')
    fd = Path(a.fd).read_bytes()
    if len(fd) != old_fd_len:
        raise SystemExit(f'FD size {len(fd)} != {old_fd_len}')
    new_field = __import__('gzip').compress(shim + fd, mtime=0) + tail
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        kern = td / 'Image.gz-dtb'
        kern.write_bytes(new_field)
        raw = td / 'raw.img'
        cmd = [sys.executable, mkbootimg, '--header_version', '4', '--kernel', str(kern),
               '--ramdisk', a.payload_packed, '-o', str(raw)]
        subprocess.run(cmd, check=True)
        img = bytearray(raw.read_bytes())
        # Keep the stock boot header's os_version so ABL sees the same version/patch
        # metadata as the stock boot_a; the AVB props below carry the same build info.
        stock_header = Path(a.stock_boot).read_bytes()[:64]
        os_version = struct.unpack_from('<I', stock_header, 16)[0]
        struct.pack_into('<I', img, 16, os_version)
        out = Path(a.out)
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(bytes(img))

    # Seal with AVB NONE + stock boot properties.
    props, rollback, loc, flags = avb_props_from_stock_boot(a.stock_boot, avbtool)
    payload = Path(a.out).read_bytes()
    salt_seed = bytearray(b'muyu-avb-salt\0boot\0')
    salt_seed += hashlib.sha256(payload).digest()
    for k in sorted(props):
        salt_seed += k.encode() + b'\0' + props[k].encode() + b'\0'
    salt = hashlib.sha256(salt_seed).hexdigest()
    cmd = [sys.executable, avbtool, 'add_hash_footer', '--image', a.out,
           '--partition_name', 'boot', '--partition_size', str(BOOT_PARTITION_BYTES),
           '--algorithm', 'NONE', '--hash_algorithm', 'sha256', '--salt', salt,
           '--rollback_index', str(rollback), '--rollback_index_location', str(loc), '--flags', str(flags)]
    for k in sorted(props):
        cmd += ['--prop', f'{k}:{props[k]}']
    subprocess.run(cmd, check=True)
    sealed = Path(a.out).read_bytes()
    report = dict(output=a.out, bytes=len(sealed), sha256=hashlib.sha256(sealed).hexdigest(),
                  kernel_field_bytes=len(new_field), dtb_tail_bytes=len(tail),
                  shim_bytes=len(shim), fd_sha256=hashlib.sha256(fd).hexdigest(),
                  os_version=os_version, salt=salt, props=props, rollback=rollback,
                  rollback_location=loc, flags=flags)
    Path(a.out_json).write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
