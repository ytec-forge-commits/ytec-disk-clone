"""Prepare fresh local seeds from the two retained synthetic lab BCD fixtures.

Never opens a disk, invokes BCDEdit, changes a hive in place or overwrites output.
The source hashes deliberately pin reviewed inputs rather than trusting a filename.
"""
import argparse
import hashlib
import json
from pathlib import Path

EXPECTED = {
    'mbr': '4649aca8f02cb1e1586d34107dc32fe0ce833acaa05736a8ba43ca7ed4005f54',
    'gpt': '7dfbf0afd2fb2a277f8afb45708df5e57c157dee9a7d987d94341facb282dafe',
}


def prepare(mbr: Path, gpt: Path, output: Path):
    inputs = {}
    for kind, source in [('mbr', mbr), ('gpt', gpt)]:
        raw = source.read_bytes()
        if hashlib.sha256(raw).hexdigest() != EXPECTED[kind]:
            raise ValueError(f'{kind}: reviewed synthetic source hash mismatch')
        inputs[kind] = raw
    output.mkdir(exist_ok=False)
    (output / 'corpus').mkdir()
    (output / 'artifacts').mkdir()
    (output / 'negative').mkdir()
    manifest = []
    for profile in range(4):
        kind = 'gpt' if profile & 1 else 'mbr'
        raw = inputs[kind]
        if profile & 2:
            # Same-width changes do not relocate REGF cells. These are derived
            # parser seeds, not a claim of native UEFI generation or bootability.
            for old, new in [('winload.exe', 'winload.efi'),
                             ('winresume.exe', 'winresume.efi')]:
                old, new = old.encode('utf-16le'), new.encode('utf-16le')
                if old not in raw:
                    raise ValueError('Required synthetic loader path missing')
                raw = raw.replace(old, new)
        seed = bytes([profile]) + bytes(15) + raw
        (output / 'corpus' / f'profile-{profile}.bin').write_bytes(seed)
        manifest.append({'profile': profile, 'sourceKind': kind,
                         'sourceSHA256': EXPECTED[kind], 'bytes': len(seed),
                         'seedSHA256': hashlib.sha256(seed).hexdigest(),
                         'derivedUefiPaths': bool(profile & 2)})
        if profile == 1:
            bad = bytearray(seed)
            bad[16 + 508] ^= 1
            (output / 'negative' / 'bad-regf-checksum.bin').write_bytes(bad)
            bad = bytearray(seed)
            bad[1] = 2  # Change reviewed Windows partition, not the hive.
            (output / 'negative' / 'wrong-reviewed-partition.bin').write_bytes(bad)
    (output / 'seed-manifest.json').write_text(
        json.dumps(manifest, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--mbr', type=Path, required=True)
    parser.add_argument('--gpt', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    options = parser.parse_args()
    prepare(options.mbr, options.gpt, options.output)
