#!/usr/bin/env python3
"""Generate package/OwnerBootIdentity.h for this board's OS line.

The owner boot set identity matches Uke/Sheng's VerifiedRoot.OwnerBootSet.v1:
the kernel (`native_owner_publish_boot_manifest`, IOKitBSDInit.cpp) computes

    sha384("VerifiedRoot.OwnerBootSet.v1\\0" || 1 || sha384(OS envelope) || 2 || sha384(SystemOS envelope))

and compares that value with /chosen/boot-manifest-hash and /chosen/owner-boot-manifest-domain. The boot
policy sidecar is header-only, so NativeUfs reconstructs each envelope from the signed header in the
RootPolicies bundle (`manifest.header.bin`, 544 bytes) followed by the block-hash table in the root
image (`manifest.bin[544:]`, the `<window>.vroot` object). `native_verified_block_manifest_sha384()`
hashes exactly those bytes. The per-policy digests below are the sha256 of each envelope's signed header,
in the root image's window order, so a policy rebuilt for another OS changes them and the loader
(SourceRootPolicies.cpp) refuses the old bundle: it binds the bundle to exactly `owner_policy_count`
envelopes. iPadOS 27.0.1 holds two (OS, SystemOS), macOS 27.3 three (OS, SystemOS, App).

    scripts/gen-muyu-owner-identity.py --policy-dir <dir with <window>/manifest.header.bin + manifest.bin>
    scripts/gen-muyu-owner-identity.py --profile macos-27.3-26C5035r --envelope-dir DIR
    scripts/gen-muyu-owner-identity.py --print   # show the values without writing

The policy directories hold headers only; the whole envelopes (header + block-hash table) come from the
root image build, scripts/build-muyu-root.py --identity, which writes this header from them.

Host only, no device I/O.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct

ROOT = Path(__file__).resolve().parents[1]
HEADER_BYTES = 160 + 384          # vr header + RSA-3072 signature, see kits/VerifiedRoot/include/verified_root.h
DOMAIN = 'VerifiedRoot.OwnerBootSet.v1'
ORDER = ('OS', 'SystemOS', 'App')  # the windows a root image holds, in manifest order
ROLES = {'OS': b'\x01', 'SystemOS': b'\x02'}   # the envelopes of the boot set, with the kernel's role bytes
SHIPPED_POLICIES = ROOT / 'scripts/policies/ipados-27.0.1-24A446'


def policy_windows(directory):
    """The windows whose signed header the directory holds, in root image order."""
    return tuple(name for name in ORDER
                 if (directory / name / 'manifest.header.bin').is_file() or (directory / name / 'manifest.bin').is_file())


def signed_policy_headers(directory, names=None):
    headers = []
    for name in names or policy_windows(directory):
        path = directory / name / 'manifest.header.bin'
        if path.is_file():
            header = path.read_bytes()
        else:
            path = path.with_name('manifest.bin')
            with path.open('rb') as stream:
                header = stream.read(HEADER_BYTES)
        if (len(header) != HEADER_BYTES or
                struct.unpack_from('<8sII', header) != (b'VROOT01\0', 1, 160)):
            raise ValueError(f'{path}: invalid signed VerifiedRoot header')
        headers.append(header)
    return headers


def domain_bytes():
    return (DOMAIN + '\0').encode()


def boot_set_hash(directory, envelope_dir=None):
    """directory: the policy headers. envelope_dir, when given, holds the whole envelopes
    (<window>/manifest.bin) where the policy directory has headers only."""
    names = policy_windows(directory)
    headers = signed_policy_headers(directory, names)
    digests = []
    for name, role in ROLES.items():
        if name not in names:
            raise ValueError(f'{directory}: the boot set needs the {name} policy')
        header = headers[names.index(name)]
        path = (Path(envelope_dir) if envelope_dir else Path(directory)) / name / 'manifest.bin'
        if not path.is_file():
            raise ValueError(f'{path}: missing signed policy envelope (header + block-hash table)')
        envelope = path.read_bytes()
        if (len(envelope) < HEADER_BYTES or
                struct.unpack_from('<8sII', envelope) != (b'VROOT01\0', 1, 160)):
            raise ValueError(f'{path}: invalid signed VerifiedRoot envelope')
        blocks = struct.unpack_from('<Q', header, 32)[0]
        metadata = path.with_name('verification.json')
        if metadata.is_file():
            expected_blocks = json.loads(metadata.read_text())['blocks_verified']
            if blocks != expected_blocks:
                raise ValueError(f'{path}: header has {blocks} blocks, expected {expected_blocks}')
        expected = HEADER_BYTES + blocks * 32
        if len(envelope) != expected:
            raise ValueError(f'{path}: envelope is {len(envelope)} bytes, expected {expected}')
        reconstructed = header + envelope[HEADER_BYTES:]
        digests.append(hashlib.sha384(reconstructed).digest())
    domain = domain_bytes()
    return hashlib.sha384(domain + ROLES['OS'] + digests[0] + ROLES['SystemOS'] + digests[1]).digest()


def c_array(name, values):
    body = ',\n    '.join('{' + ', '.join(f'0x{byte:02x}' for byte in chunk) + '}' for chunk in values)
    return f'static const uint8_t {name}[{len(values)}][32] = {{\n    {body},\n}};\n'


def c_bytes(name, data):
    return ('static const uint8_t ' + name + f'[{len(data)}] = {{'
            + ', '.join(f'0x{byte:02x}' for byte in data) + '};\n')


def render_header(hash_value, domain, names, digests):
    return ('/* Generated by scripts/gen-muyu-owner-identity.py; do not edit. */\n'
            '#pragma once\n#include <stdint.h>\n\n'
            '/* /chosen/boot-manifest-hash and [payload.adt] boot_manifest_hash must carry this value. */\n'
            + c_bytes('owner_boot_set_hash', hash_value)
            + '\n/* /chosen/owner-boot-manifest-domain must carry this value. */\n'
            + c_bytes('owner_boot_set_domain', domain)
            + "\n/* The envelopes this OS line's RootPolicies bundle holds: the loader refuses any other count. */\n"
            + f'static const unsigned owner_policy_count = {len(names)};\n'
            + f"\n/* sha256 of each policy envelope's signed header, in {', '.join(names)} order. */\n"
            + c_array('owner_policy_header_sha256', digests))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--policy-dir', type=Path, help='directory holding <window>/ signed headers or envelopes')
    parser.add_argument('--profile', help='use scripts/policies/<profile> (default: ipados-27.0.1-24A446)')
    parser.add_argument('--envelope-dir', type=Path,
                        help='directory holding <window>/manifest.bin, the whole envelopes (default: the policy directory)')
    parser.add_argument('--out', type=Path, default=ROOT / 'package/OwnerBootIdentity.h')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--print', action='store_true', help='print the values and the header to stdout')
    mode.add_argument('--check', action='store_true', help='check the committed header against the signed inputs')
    parser.add_argument('--kernel', type=Path, help='also check the compiled boot identity and signed-header digests')
    args = parser.parse_args()
    if args.policy_dir is None:
        args.policy_dir = ROOT / 'scripts' / 'policies' / (args.profile or 'ipados-27.0.1-24A446')
    names = policy_windows(args.policy_dir)
    if not names:
        raise SystemExit(f'{args.policy_dir}: no signed policy headers')
    hash_value = boot_set_hash(args.policy_dir, args.envelope_dir)
    domain = domain_bytes()
    digests = [hashlib.sha256(header).digest() for header in signed_policy_headers(args.policy_dir, names)]
    print(f'boot_set_hash (sha384 of {DOMAIN!r} + NUL): {hash_value.hex()}')
    print(f'domain        (ASCII {DOMAIN!r} + NUL): {domain.hex()}')
    for name, digest in zip(names, digests):
        print(f'{name} signed-header sha256: {digest.hex()}')
    if args.kernel:
        kernel = args.kernel.read_bytes()
        if any(value not in kernel for value in (hash_value, domain, b''.join(digests))):
            raise SystemExit(f'{args.kernel} lacks the compiled Muyu root policy identity')
    header = render_header(hash_value, domain, names, digests)
    if args.print:
        print(header)
        return
    if args.check:
        if args.out.read_text(encoding='utf-8') != header:
            raise SystemExit(f'{args.out} differs from the signed root policies')
        return
    args.out.write_text(header, encoding='utf-8', newline='\n')
    print(f'wrote {args.out}')


if __name__ == '__main__':
    main()
