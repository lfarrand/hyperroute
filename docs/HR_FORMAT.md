# HyperRoute PCB format 1.0

A file holds one complete board revision. Use the same stem for its separate
`.kicad_pro` and `.kicad_dru` files. Conversion does not copy those files. Keeping
the project beside the board matters when routing with non-default rules.

```sh
hyperroute --pcb-in board.kicad_pcb --save-hr board.hr
hyperroute --inspect-hr board.hr
hyperroute --pcb-in board.hr --audit-board
hyperroute --pcb-in board.hr --pcb-out routed.hr
hyperroute --pcb-in routed.hr --export-kicad routed.kicad_pcb
```

The desktop document opens either suffix. Enter a new destination ending in
`.hr` and choose **Save As**. Save and reload preserve the selected format.
Quick Route chooses `.routed.hr` for a binary board.

## Envelope

All fixed-width integers are unsigned little-endian. There is no alignment
padding. Offsets and lengths are in bytes. Intervals exclude the end.

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 8 | Magic, hex `48 52 50 43 42 00 0d 0a` |
| 8 | 2 | Major version 1 |
| 10 | 2 | Minor version 0 |
| 12 | 4 | Flags, zero on write. Bits 31–16 require support. Bits 15–0 are advisory. |
| 16 | 8 | Total size including footer |
| 24 | 4 | Directory entry count, 11 |
| 28 | 4 | CRC32C of bytes [0, 28) |
| 32 | 396 | Eleven 36-byte entries in the order below |
| 428 | variable | Contiguous payloads in directory order |
| size − 40 | 32 | Raw SHA-256 digest of bytes [0, size − 40) |
| size − 8 | 8 | Sentinel, hex `48 52 45 4e 44 00 0d 0a` |

A reader accepts later minor versions with the same layout. Reject an unknown
major, any unknown required bit, a missing, repeated or reordered section, an
empty extent, a gap, overlap or extra byte. CRC32C uses the reflected Castagnoli
polynomial `0x82f63b78`, initial value and final XOR `0xffffffff`.
The digest and checksums detect damage. Anyone able to change the board can
also recompute them. They provide no authentication or encryption.

Each entry contains four literal ASCII tag bytes, u32 encoding (0 raw, 1 LZ),
u64 absolute offset, u64 stored length, u64 decoded length, and u32 CRC32C
of the decoded payload. Raw lengths must agree. Compressed data must be shorter.

## Sections and record order

| Index | Tag | Contents |
|---:|---|---|
| 0 | META | Nine u64 values, always raw |
| 1 | STRT | Interned strings in first-use order |
| 2 | ORDR | Root framing and interleaving of the typed streams |
| 3 | LYRS | `layers`, `setup` including stackup, and `general` |
| 4 | NETS | `net` |
| 5 | FPRT | `footprint` and `module`, including pads and local graphics |
| 6 | TRKS | `segment` and `arc` |
| 7 | VIAS | `via` |
| 8 | ZONE | `zone`, including nested polygons and fills |
| 9 | GRPH | Heads starting with `gr_`, plus `dimension` and `image` |
| 10 | RULE | All other root items including the root head, properties and opaque records |

META stores the exported text byte count, total number of lists and atoms
excluding the root list, and counts of layers, nets, footprints, segments,
arcs, vias and zones in the native model. A full read checks these against
the decoded board. A named net can have a synthetic ID.

Except for META and an explicit binary64 field, values in decoded sections
are unsigned canonical LEB128. Each byte contributes its low seven bits,
least significant group first. Bit 7 means another byte follows. Reject
redundant high zero groups and values over 64 bits.

STRT starts with a count. Each string has a byte count and exactly that
many UTF-8 bytes. No NUL, overlong sequence, surrogate or code point above
U+10FFFF is allowed. References start at zero. A string is either the
original spelling of an atom (including quotes and escapes) or a gap
(whitespace and line comments, possibly empty). Reuse identical bytes.

ORDR holds the gap ID before the opening parenthesis, the root item count,
one section index per item including the root head, the gap ID before the
closing parenthesis and the gap ID after it. Read one complete node from the
indicated stream for each item. A top-level list selects its stream by its
head. Top-level atoms use RULE. Each typed stream ends with one zero byte
after its last node, even when the stream has no nodes.

Each node starts with a gap ID and an opcode. Append the gap first.

| Opcode | Following fields and meaning |
|---:|---|
| 0 | Open a list. Read children until opcode 1. |
| 1 | Close the current list after its gap. |
| 2, 3, 4 | One ZigZag delta in the scalar, X or Y channel respectively. |
| 5 | Eight little-endian IEEE-754 binary64 bytes followed by a spelling ID. Check both agree. |
| 6 and above | Atom spelling at string ID opcode − 6. |

All three prior integer values start at zero and persist in ORDR traversal
order across section boundaries. The first and second arguments of `start`,
`end`, `mid`, `xy`, `at`, `center`, `offset` and `size` select X and Y.
Other numbers use the scalar channel. Multiply canonical decimals by
1,000,000 using decimal digits, giving nanometres for millimetre coordinates.
The magnitude must be less than 2^60. A delta d maps to 2d when nonnegative
and −2d−1 otherwise. Render with no redundant zeroes or decimal point.
A spelling that would change, including negative zero, trailing zeroes,
exponents or a sub-nanometre fraction, uses opcode 5 when representable
as a finite double. Other tokens keep their spelling ID. Only integer
opcodes update the prior value. The exact spelling preserves the original
source spans and round-trip precision, including values outside binary64.

The reader constructs the record tree and original editable byte spans
together. It shares atom unescaping and board interpretation with the text
reader. Net IDs are sparse source identities. Layer references are names.
The native model checks copper references after resolving named nets.
An unedited export retains every original byte, including comments and line
endings. Apply edits through the board edit API and parse the resulting
revision before saving. Changing a derived vector alone does not edit the
source records.

## Compression

Each compressed section starts with an empty history. A control byte below
128 copies the next control + 1 literal bytes. A control byte of 128 or
more copies control − 128 + 4 bytes from a u16 little-endian backward
distance immediately following the control byte. Copy forward, allowing
overlap. The distance must be in [1, bytes already decoded]. No block may
overrun its input or declared output. Consume all input and produce exactly
the declared size. The writer uses the latest candidate in a 65,536-slot
four-byte hash table and stores raw payloads when compression would expand
them. No dictionary or external compressor is needed.

## API, limits and failure handling

Include `kr/hr_format.hpp`. `write_hr_bytes(pcb)` returns a binary string.
Pass `HrWriteOptions{false}` to disable compression. `write_hr_file(path, pcb)`
writes an exclusive sibling temporary file and syncs it before replacement.
Windows uses FlushFileBuffers and MoveFileExW with replace-existing and
write-through. POSIX uses fsync, rename and a directory sync. If the last
sync fails the error reports that replacement has already happened.
Desktop edits use the document transaction with its source checks, backups
and rollback across the board and companions.

`inspect_hr_file` reads only the first 500 bytes and the file length.
`inspect_hr_bytes` has the same checks. Both check header CRC, extents,
budgets and META CRC. Treat this as a preview. The CLI inspection and
`read_hr_file` / `read_hr_bytes` verify the full digest, sentinel, all
section checksums and the board. The CLI conversion and inspection paths
preserve opaque records. Routing uses the strict native reader.

Default `HrReadLimits` allow 256 MiB on disk, 128 MiB per decoded section,
256 MiB total decoded payload, 256 MiB exported text, two million strings
and eight million nodes. The native record ceiling also applies. Maximum
list depth is 512 including the root. Set lower limits for untrusted batch
inputs. Counts never directly request an unchecked allocation. Errors carry
an `hr.*` diagnostic or the native reader's line and reason.

Run the Catch2 filter `[hr]` with `KR_HR_DEMOS` set to the installed demos
directory for the five-board comparison. With `KR_FUZZ=ON`, run
`fuzz_hr_format` on a writable copy of `fuzz/hr_corpus`.

## File I/O screen, 2026-12-29

On StudyPC (Ryzen 9 9950X3D2, Windows, MSVC 14.52 Release, ordinary pages),
CLI conversion and export reproduced the input bytes on all eight demos and
all 21 KRT boards. These checks cover file conversion only.

The PC was in use. These five installed demos give a shared-machine screen
with no speed claim. In one process, read the text file into a board, save
the board with default compression and durable replacement, read the binary
file with full verification, then check the exported bytes. Discard one
warm-up per board. Each time cell gives minimum / median / maximum in ms
over the next three passes. The percentage is binary bytes divided by source
bytes. Full reads include building the editable model.

| Demo | Text bytes | HR bytes | Size | Text read | HR save | HR read |
|---|---:|---:|---:|---:|---:|---:|
| pic_programmer | 664680 | 166913 | 25.11% | 19.55 / 22.20 / 22.97 | 27.31 / 30.15 / 37.60 | 32.90 / 32.97 / 34.27 |
| video | 5979548 | 1271849 | 21.27% | 228.63 / 230.12 / 262.62 | 204.88 / 228.41 / 257.73 | 287.56 / 290.62 / 305.46 |
| interf_u | 642558 | 175075 | 27.25% | 23.61 / 24.20 / 28.91 | 23.59 / 26.27 / 27.24 | 35.21 / 35.54 / 36.00 |
| complex_hierarchy | 929640 | 218039 | 23.45% | 29.47 / 31.44 / 32.13 | 22.56 / 24.61 / 27.12 | 29.17 / 40.47 / 40.76 |
| coldfire | 2813171 | 665734 | 23.66% | 74.78 / 81.37 / 85.35 | 70.94 / 81.41 / 90.44 | 96.54 / 101.62 / 110.92 |
