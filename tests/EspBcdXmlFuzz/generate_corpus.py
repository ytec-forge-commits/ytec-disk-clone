"""Create independent synthetic v1 and v2 ESP BCD/LOG XML record seeds."""

import argparse
import hashlib
import struct
import zlib
from pathlib import Path

RECORD_BYTES = 1024
FILE_START = 216


def write_file(record: bytearray, slot: int, file_id: int, serial: int, length: int) -> None:
    at = FILE_START + slot * 80
    struct.pack_into("<Q", record, at, serial)
    record[at + 8] = file_id
    struct.pack_into("<QQQ", record, at + 24, length, 100 + file_id, 200 + file_id)
    record[at + 48] = file_id


def record(state: int, dual_xml: bool = False) -> bytes:
    data = bytearray(RECORD_BYTES + (160 if dual_xml else 0))
    data[:8] = b"YTEBXM01"
    struct.pack_into("<II", data, 8, 2 if dual_xml else 1, len(data))
    data[16] = 0x71
    struct.pack_into("<III", data, 32, state, 0b1011, 0b0101)
    data[64] = 0x7A
    struct.pack_into("<Q", data, 96, 16 * 1024**3)
    data[104] = 0x11
    partitions = (
        (1, 1024**2, 260 * 1024**2),
        (2, 512 * 1024**2, 8 * 1024**3),
        (3, 9 * 1024**3, 1024**3),
    )
    for i, (guid_byte, offset, length) in enumerate(partitions):
        at = 120 + i * 32
        data[at] = guid_byte
        struct.pack_into("<QQ", data, at + 16, offset, length)
    for slot, file_id, serial, length in (
        (0, 1, 71, 8192),
        (1, 2, 71, 0),
        (3, 3, 71, 4096),
        (4, 4, 71, 8192),
        (6, 5, 71, 0),
        (8, 6, 72, 4096),
        (9, 7, 72, 4096),
    ):
        write_file(data, slot, file_id, serial, length)
    if dual_xml:
        write_file(data, 10, 8, 73, 1376)
        write_file(data, 11, 9, 73, 1460)
    struct.pack_into("<I", data, len(data) - 4, zlib.crc32(data[:-4]))
    return bytes(data)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    prepared = record(0)
    files = {
        "prepared.bin": prepared,
        "committed-journal.bin": prepared + record(1),
        "rolled-back-journal.bin": prepared + record(2),
        "dual-xml-prepared.bin": record(0, True),
        "dual-xml-committed-journal.bin": record(0, True) + record(1, True),
        "dual-xml-rolled-back-journal.bin": record(0, True) + record(2, True),
    }
    for name, data in files.items():
        path = args.output / name
        if path.exists():
            if path.read_bytes() != data:
                raise RuntimeError(f"Existing corpus differs: {path}")
        else:
            with path.open("xb") as stream:
                stream.write(data)
        print(f"{name} bytes={len(data)} sha256={hashlib.sha256(data).hexdigest()}")


if __name__ == "__main__":
    main()
