"""Reproduce synthetic WinRE v1 fixtures using independent struct/zlib codecs."""
from hashlib import sha256
from pathlib import Path
import struct
import zlib


def record(mask: int, state: int) -> bytes:
    data = bytearray(384)
    data[:8] = b"YTWRMD01"
    struct.pack_into("<II", data, 8, 1, 384)
    data[16] = 1
    struct.pack_into("<II", data, 32, state, mask)
    for slot in range(4):
        if slot % 2 == 0 and not (mask & (1 << (slot // 2))):
            continue
        value = slot + 1
        struct.pack_into(
            "<Q16sQQQ32s", data, 48 + 80 * slot,
            10, bytes([value]) + bytes(15), 100, 11, 12,
            bytes([value]) + bytes(31),
        )
    struct.pack_into("<I", data, 380, zlib.crc32(data[:380]))
    return bytes(data)


def write_new_or_identical(path: Path, data: bytes) -> None:
    if path.exists():
        if path.read_bytes() != data:
            raise RuntimeError(f"Refusing to replace changed fixture: {path.name}")
        return
    with path.open("xb") as output:
        output.write(data)


def main() -> None:
    root = Path(__file__).resolve().parent
    corpus = root / "Corpus"
    corpus.mkdir(exist_ok=True)
    manifest = ["# SHA-256 of decoded bytes, byte length, filename\n"]
    for mask in range(4):
        prepared = record(mask, 0)
        for state, name in ((0, "prepared"), (1, "committed"), (2, "rolled-back")):
            raw = prepared if state == 0 else prepared + record(mask, state)
            filename = f"prior-mask-{mask}-{name}.hex"
            encoded = "\n".join(raw.hex()[i:i + 64] for i in range(0, len(raw) * 2, 64)) + "\n"
            write_new_or_identical(corpus / filename, encoded.encode("ascii"))
            manifest.append(f"{sha256(raw).hexdigest()} {len(raw)} {filename}\n")
    write_new_or_identical(root / "CORPUS-MANIFEST.txt", "".join(manifest).encode("ascii"))
    print("12 synthetic fixtures and their manifest verified; existing bytes preserved")


if __name__ == "__main__":
    main()
