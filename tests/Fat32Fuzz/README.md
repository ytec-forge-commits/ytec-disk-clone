# FAT32 snapshot inspection fuzzing

This opt-in harness instruments the production `fat32_snapshot.cpp` with
MSVC libFuzzer and AddressSanitizer. It performs no device or file I/O.
Enable `YTEC_BUILD_FAT32_LIBFUZZER=ON` in a separate MSVC 19.50+ fuzz build,
then build `ytec-fat32-libfuzzer`.

Each input of at most 192 bytes is also a compact mutation program over the
independently constructed synthetic FAT32 fixture. Each six-byte instruction
contains a little-endian offset, a byte value, and a replace/XOR selector.
Every input is additionally passed as a raw span to the actual inspector.
Accepted output ranges must remain within the immutable input buffer.

Run with a bounded duration, `-max_len=192`, and an existing empty artifact
directory. Retain failing inputs. A short run establishes only the observed
cases; it does not exhaust FAT profiles, LFN trees, or resource bounds.
Unit tests independently cover valid Unicode LFN, directory parent bindings,
alias collisions, fragmented files and selected parser budget boundaries.

The fixture and seed programs contain only original synthetic bytes. Native
Windows ESP files must not be added to this corpus or distributed with it.
