#!/usr/bin/env python3
"""Package the UNXNFAT1 payload as an extra `unixnu_payload` vendor_boot v4 ramdisk
fragment, keeping the stock platform ramdisk fragment and stock DTB/bootconfig, and
seal the result with an AVB NONE hash footer carrying the stock vendor_boot props."""
import argparse, hashlib, json, os, struct, subprocess, sys
from pathlib import Path

PAGE = 4096
VENDOR_PARTITION_BYTES = 100663296   # 96 MiB (LUN4 vendor_boot_a/b: 24576 blocks)
AVBTOOL = os.environ.get('AVBTOOL', 'avbtool.py')
TABLE_OFFSET = 28 + 2048 + 4 + 16 + 8 + 8


def align(v, a=PAGE):
    return (v + a - 1) // a * a


def vbmeta_meta(stock):
    """Extract props / rollback / flags from the stock vendor_boot AVB footer."""
    footer = stock[-64:]
    if footer[:4] != b'AVBf':
        return {}, 0, 0, 0
    orig, voff, vsize = struct.unpack_from('>3Q', footer, 12)
    if voff + vsize > len(stock):
        raise SystemExit('stock vendor_boot AVB footer points outside image')
    vmf = Path('/tmp/stock-vendor-vbmeta.img')
    vmf.write_bytes(stock[voff:voff + vsize])
    info = subprocess.check_output([sys.executable, AVBTOOL, 'info_image', '--image', str(vmf)], text=True)
    props, rollback, loc, flags = {}, 0, 0, 0
    for line in info.splitlines():
        s = line.strip()
        if s.startswith('Prop: ') and ' -> ' in s:
            key, val = s[len('Prop: '):].split(' -> ', 1)
            props[key] = val.strip().strip("'")
        elif s.startswith('Rollback Index:'):
            rollback = int(s.split(':', 1)[1].strip())
        elif s.startswith('Rollback Index Location:'):
            loc = int(s.split(':', 1)[1].strip())
        elif s.startswith('Flags:'):
            flags = int(s.split(':', 1)[1].strip())
    return props, rollback, loc, flags


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--stock', required=True)
    ap.add_argument('--payload-packed', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--out-json', required=True)
    ap.add_argument('--avbtool', default=AVBTOOL, help='path to AOSP avbtool.py')
    a = ap.parse_args()

    stock = Path(a.stock).read_bytes()
    if stock[:8] != b'VNDRBOOT':
        raise SystemExit('stock vendor_boot magic missing')
    version, page = struct.unpack_from('<2I', stock, 8)
    if (version, page) != (4, PAGE):
        raise SystemExit('expected vendor_boot v4 page 4096')
    ramdisk_size0 = struct.unpack_from('<I', stock, 24)[0]
    ramdisk_addr = struct.unpack_from('<I', stock, 20)[0]
    dtb_size = struct.unpack_from('<I', stock, 2100)[0]
    table_size0, table_count0, table_entry, bootconfig_size = struct.unpack_from('<4I', stock, TABLE_OFFSET)
    if table_entry < 44 or table_size0 < table_count0 * table_entry:
        raise SystemExit('unexpected stock vendor_boot table geometry')
    dtb_start0 = align(PAGE + ramdisk_size0)
    table_start0 = align(dtb_start0 + dtb_size)
    bootconfig_start0 = align(table_start0 + table_size0)
    stock_ramdisk = stock[PAGE:PAGE + ramdisk_size0]
    stock_table = stock[table_start0:table_start0 + table_size0]
    dtb = stock[dtb_start0:dtb_start0 + dtb_size]
    bootconfig = stock[bootconfig_start0:bootconfig_start0 + bootconfig_size]
    props, rollback, loc, flags = vbmeta_meta(stock)

    payload = Path(a.payload_packed).read_bytes()
    if len(payload) > 90 * 1024 * 1024:
        raise SystemExit('packed payload too large for vendor_boot fragment')

    # Replace the stock platform ramdisk with the packed payload: stock ramdisk (39 MiB)
    # plus the 61 MiB payload no longer fits in the 96 MiB partition.  Keep the stock
    # fragment type (platform=1) so ABL still hands it to the booted image as initrd,
    # and name it `unixnu_payload` so UniXNURamDiskDxe can also find it directly.
    frag_off = 0
    frag_type = 1
    if table_count0 >= 1:
        frag_type = struct.unpack_from('<I', stock_table, 8)[0]
    header = bytearray(stock[:PAGE])
    ramdisk_total = len(payload)
    struct.pack_into('<I', header, 24, ramdisk_total)
    struct.pack_into('<I', header, 20, ramdisk_addr)
    extra = bytearray(table_entry)
    struct.pack_into('<3I', extra, 0, len(payload), frag_off, frag_type)
    name = b'unixnu_payload\0'
    if len(name) > table_entry - 12:
        raise SystemExit('table entry too small for fragment name')
    extra[12:12 + len(name)] = name
    table = bytes(extra)
    table_count = 1
    struct.pack_into('<4I', header, TABLE_OFFSET, len(table), table_count, table_entry, len(bootconfig))

    dtb_start = align(PAGE + ramdisk_total)
    table_start = align(dtb_start + len(dtb))
    bootconfig_start = align(table_start + len(table))
    total = bootconfig_start + len(bootconfig)
    if total > VENDOR_PARTITION_BYTES - 64:
        raise SystemExit(f'vendor_boot content {total} bytes exceeds partition {VENDOR_PARTITION_BYTES}')

    image = bytearray(total)
    image[0:PAGE] = header
    image[PAGE:PAGE + len(payload)] = payload
    image[dtb_start:dtb_start + len(dtb)] = dtb
    image[table_start:table_start + len(table)] = table
    image[bootconfig_start:bootconfig_start + len(bootconfig)] = bootconfig
    out = Path(a.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(bytes(image))

    salt_seed = bytearray(b'muyu-avb-salt\0vendor_boot\0')
    salt_seed += hashlib.sha256(bytes(image)).digest()
    for k in sorted(props):
        salt_seed += k.encode() + b'\0' + props[k].encode() + b'\0'
    salt = hashlib.sha256(salt_seed).hexdigest()
    cmd = [sys.executable, a.avbtool, 'add_hash_footer', '--image', str(out),
           '--partition_name', 'vendor_boot', '--partition_size', str(VENDOR_PARTITION_BYTES),
           '--algorithm', 'NONE', '--hash_algorithm', 'sha256', '--salt', salt,
           '--rollback_index', str(rollback), '--rollback_index_location', str(loc),
           '--flags', str(flags)]
    for k in sorted(props):
        cmd += ['--prop', f'{k}:{props[k]}']
    subprocess.run(cmd, check=True)
    sealed = out.read_bytes()
    report = dict(output=str(out), bytes=len(sealed), sha256=hashlib.sha256(sealed).hexdigest(),
                  payload_bytes=len(payload), payload_offset=frag_off,
                  stock_ramdisk_bytes=ramdisk_size0, stock_table_entries=table_count,
                  dtb_bytes=len(dtb), bootconfig_bytes=len(bootconfig),
                  props=props, rollback_index=rollback, rollback_location=loc, flags=flags,
                  salt=salt, stock_sha256=hashlib.sha256(stock).hexdigest())
    Path(a.out_json).write_text(json.dumps(report, indent=2) + '\n')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
