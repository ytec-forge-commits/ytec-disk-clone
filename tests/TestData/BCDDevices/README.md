# Synthetic BCD device references / 合成BCD参照

These hex files contain synthetic element payloads, not a redistributed BCD hive,
Microsoft executable, WIM or operating-system image. `manifest.json` records the
raw-byte lengths, SHA-256 and independent typed observations. Decode whitespace-free
hex before hashing; do not hash the textual `.hex` file as if it were its payload.

Windows 10 build 19045's Microsoft BCD WMI provider created six elements in a new,
explicit scratch store (v531). `GetElementWithFlags(Type, 1)` returned qualified
partition semantics; `GetElement` returned ramdisk/file semantics. Independent
`Get-Disk` / `Get-Partition` observations identify the scratch GPT parent. The
production bounded hive reader extracted the exact payloads (v532). No system-store
export, live source/target BCD edit, or product WMI dependency is involved.
The earlier MBR ramdisk vector came from a separate Microsoft `bcdedit` staged-store
trial (v404); its disk signature and partition offset were independently observed.
It is not described as a qualified WMI observation from v531.

Microsoft documents the [qualified-partition semantic fields](https://learn.microsoft.com/en-us/previous-versions/windows/desktop/bcd/bcddevicequalifiedpartitiondata)
and [GetElementWithFlags](https://learn.microsoft.com/en-us/previous-versions/windows/desktop/bcd/getelementwithflags-bcdobject).
Those pages do **not** specify the binary offsets below. This is a deliberately
bounded decoder profile derived from native synthetic observations, not a universal
documented BCD binary protocol or a claim of all-Windows/WinPE compatibility.

このデータは合成elementのみです。公式WMIの意味情報と、実際に生成されたraw bytesを別々に
照合しました。未知の形式・予約領域・識別子の欠落は拒否し、推測で補完しません。
読取り成功や論理区画の一致だけで、物理ディスクへの書込み権限やWinRE登録成功を認めません。

## Observed profile

Integers are little-endian; GUIDs retain the Windows in-memory/on-disk byte order.
Only `REG_BINARY` and at most 512 bytes are accepted. A plain qualified partition
element is exactly 88 bytes: 16 bytes of additional-options GUID followed by the
72-byte native qualified-partition descriptor. Offsets in the next table are
relative to that **inner descriptor**, not the outer element.

| Inner offset | Bytes | Meaning |
|---|---:|---|
| 0 | 4 | Native descriptor type = 6 |
| 4 | 4 | Reserved, zero |
| 8 | 4 | Descriptor size = 72 |
| 12 | 4 | Reserved, zero |
| 16 | 16 | GPT partition GUID, or MBR byte offset (u64) plus 8 zero bytes |
| 32 | 4 | Reserved, zero |
| 36 | 4 | **Observed wire style: GPT=0, MBR=1** |
| 40 | 16 | GPT disk GUID, or MBR signature (u32) plus 12 zero bytes |
| 56 | 16 | Reserved, zero |

The documented WMI `PartitionStyle` enum has **GPT=1, MBR=0**, the inverse of
this observed wire field. Never cast or copy the enum as a raw binary offset.
Both GPT GUIDs must be nonzero. MBR signature and full-width offset must be
nonzero, and the byte offset must be sector aligned (512 bytes).

The observed WinRE ramdisk/file profile has a nonzero options GUID at outer 0,
fixed control fields at 16/20/32/56/64, bounded lengths at 24/60, the same 72-byte
partition descriptor at 68, and one terminated UTF-16 root-relative path at 140.
All reserved fields must be zero. The decoder rejects embedded NULs, malformed
surrogates, UNC, traversal, streams, empty components and trailing-dot/space
aliases; valid Japanese and surrogate pairs remain exact. This path validation
does not open or authorize a filesystem object.

## Evidence and limits

Seven unit-test groups cover native vectors, full-width identities, mismatch of
each target field, truncation/type/length/reserved/unknown-profile rejection and
path/UTF-16 negatives. v543 also read all six elements directly from the transferred
native 12 KiB hive through the production hive reader and new decoder. All decoded
values matched the independent WMI/runtime oracle; the hive hash was unchanged.
The full hive and local trial receipts remain ignored, rather than distributed.
v549 additionally decoded the recovery device/osdevice and SDI parent directly
from the earlier staged native WinRE hive. All three identified the independently
observed historical synthetic MBR target, with exact options/WIM path and unchanged
hive hash. This is not a fresh physical-target or complete boot-graph proof.

See [the dedicated fuzz target](../../BCDDeviceFuzz/README.md). No result here
proves bootability, physical-target identity, BCD graph coherence, WinRE publication
or recovery authority. Those require their own held-target/product tests.

## Explicit WinRE binding subgraph

`validate_winre_bcd_bindings_from_hive` now checks a selected subgraph from one
bounded file read and one immutable in-memory hive snapshot. The caller supplies
independently reviewed Windows-loader, recovery-loader and ramdisk-options GUIDs,
Windows/recovery logical partitions, BIOS/EFI mode and a known recovery directory.
The three IDs must be distinct; both partition references must identify the same
logical disk. Every object sibling must still pass the bounded object reader.

| Selected role | Required explicit elements |
|---|---|
| Windows loader | `11000001` device, `21000001` osdevice, `12000002` loader path, `22000002` systemroot, `14000008` single recovery sequence, `16000009` true recovery flag |
| Recovery loader | `11000001` WIM device, `21000001` WIM osdevice, `12000002` loader path, `22000002` systemroot, `26000022` true WinPE flag |
| Ramdisk options | `31000003` SDI parent device, `32000004` SDI path |

Both WIM devices must name the expected options GUID, partition and WIM path.
Plain devices must carry no additional-options GUID. Strings and single-GUID
MULTI_SZ values require their exact types/lengths/terminators; flags are exactly
one binary byte. Main-loader WinPE may be absent in a fully validated element
index, or explicitly false; a malformed present key/value is never absence.
Windows/System32/Recovery and Recovery/WindowsRE paths are supported explicitly.
GPT/EFI synthetic-path tests do not constitute a UEFI boot trial.

v555 first failed against the unimplemented verifier, then v556 passed the initial
five synthetic-hive groups. The final nine groups also exercise every missing
required edge, exact scalar termination, GPT identifiers, EFI/BIOS path mismatch,
present optional-key corruption and both recovery directories. v557 ran the actual
historical Microsoft-generated WinRE hive through the new one-snapshot verifier:
all thirteen edges passed, a changed 64-bit expected offset failed, and file SHA-256
was unchanged. The full saved hive is not distributed here.

This subgraph check does not evaluate every inherited setting or boot-manager
selection, inspect XML/WIM/SDI contents, authorize a physical target, or publish
metadata. The new verifier is outside the earlier device-only fuzz campaign.

The pure `validate_winre_bcd_bindings(span, expected)` counterpart shares the same
4096..16 MiB bounds and parser. It performs no file or registry I/O; callers keep
the snapshot immutable and retain independent file/target authority. Two further
groups prove snapshot isolation from a later file mutation and malformed/dirty/
out-of-bound snapshot rejection. v580 read the historical native hive through an
exact held read-only handle and passed this API; changing the full-width expected
offset failed and file identity/hash stayed unchanged. This is a host saved-file
check, not a native VM or boot trial of the new API. Earlier device-only fuzz
results still do not cover the subgraph parser.

## Stage preparation plan

`build_winre_bcd_stage_plan` discovers the one normal Windows loader by its
two exact partition references, known loader/root paths and non-PE profile.
The same raw object type is also used by WinRE, so taking the first loader is
unsafe. An optional associated resume object must have the resume role, both
Windows partition references, `winresume.exe`/`.efi` and `hiberfil.sys` paths.
The two fresh recovery/options IDs must be absent from every object. A new
inherit edge requires the explicit existing loader-settings GUID and known role.

Eight additional groups cover normal/resume ambiguity and mismatch, fresh-ID
collisions, the introduced inherit edge, GPT/EFI and recovery fallback, native
volume syntax/association, dirty input and size bounds. v600 executed all 18
production-generated tails with an explicit held scratch `/store` in the native
synthetic VM. All children succeeded on the same file object; the sealed pure
snapshot verifier and a separate resume recovery-pair readback passed.

This is a command plan, not a production writer or physical authority. The real
executor must protect the target, volumes, ancestors and exact file, prepend
`/store` to every command, verify all relevant final settings and coherently
publish BCD/XML alongside held WIM/SDI. Real WinRE boot remains unverified. The
earlier device-only fuzz campaign covers neither this planner nor the hive graph.
