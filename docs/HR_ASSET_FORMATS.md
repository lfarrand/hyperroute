# Native assets, version 1.0

The library target is `kr_hr_assets`. The public API in
`include/kr/hr_asset_format.hpp` lives in `kr::hr_asset`. Binary strings carry
arbitrary bytes, including zero. Text is UTF-8. No installed compressor or
external schema is needed.

| Extension | First five ASCII bytes | Contents | Text interchange |
| --- | --- | --- | --- |
| `.hr_sch` | HRSCH | One sheet | `.kicad_sch` |
| `.hr_sym` | HRSYM | A symbol library document or a native symbol | `.kicad_sym` |
| `.hr_fp` | HRFP_ | A footprint document or a package specification | `.kicad_mod` |
| `.hr_lib` | HRLIB | Named symbols, footprints and orderable devices | Archive |
| `.hr_pro` | HRPRO | Project settings and pinned inputs | `.kicad_pro` |

## Working with files

```sh
hyperroute-asset convert demo.kicad_sch demo.hr_sch
hyperroute-asset convert demo.hr_sch restored.kicad_sch
hyperroute-asset pack-lib parts.hr_lib gates.kicad_sym case.kicad_mod
hyperroute-asset extract-lib parts.hr_lib restored
hyperroute-asset pack-project demo.hr_pro --board demo.hr --schematic demo.hr_sch --lib parts.hr_lib --kicad-pro demo.kicad_pro
hyperroute-asset inspect parts.hr_lib
hyperroute-asset verify parts.hr_lib
```

`convert` uses the matching extensions above. It returns the original text
including escapes, line endings, whitespace, numbers, and unknown fields.
For a packed project this exports the original project JSON only. Native
records without source text have no such export. `pack-lib` accepts text
and native symbol and footprint files. Each input basename identifies one
member, which can itself contain a whole symbol library. Duplicate names
fail. Extraction refuses paths and existing destinations. A typed device
extracts as a one-member bundle. Project paths are relative to the output
folder. Supply one board, one sheet and any number of `--lib` arguments
for native libraries, symbols and footprints. Project JSON is optional.
The board is hashed as opaque bytes. Its codec is independent.

`inspect` reads 140 bytes at four offsets regardless of the number of members.
It reports the footer digest as stored, with `verified: false`. The compression
ratio is file bytes divided by source text bytes, or by raw section bytes
when there is no source. `verify` checks the complete file, including the
directory, every checksum and the decoded structure. It does not open project
references, run an electrical check or authenticate the producer. Check pins
against the actual files before using a project transfer. A digest stored
with its data detects corruption but cannot establish trust in its author.

Use `import_text` and `export_text` for text assets. Keep the owning `Asset`
alive while using the exported view. Pass a `SchematicLibSymbol`,
`FootprintSpec`, `HrLibrary` or `HrProjectManifest` directly to
`encode_hr_asset` or `write_hr_asset_file`. Pass `false` as the compression
argument for raw sections. `load_hr_schematic` accepts an optional map of
child sheet texts under their original relative names. `resolve_hr_schematic`
resolves the single decoded sheet. No implicit traversal of external references
takes place.

## Envelope

All fixed-width numbers are little-endian. There is no alignment or padding.
Each magic consists of the five bytes above followed by hex `00 0d 0a`.
A known native suffix must agree with the magic.

| Offset | Type | Meaning |
| ---: | --- | --- |
| 0 | 8 bytes | Magic |
| 8 | u16 | Major, must be 1 |
| 10 | u16 | Minor, written as 0 |
| 12 | u32 | Flags, written as 0. Bits 0–15 are advisory and bits 16–31 required. No required bit is defined |
| 16 | u64 | Exact file length, including footer |
| 24 | u32 | Directory entry count N |
| 28 | u32 | CRC32C of bytes 0 through 27 |

Newer minor versions must retain the grammar or set a required bit. The
directory begins at 32 and contains N entries of 36 bytes in payload order.

| Entry offset | Type | Meaning |
| ---: | --- | --- |
| 0 | 4 ASCII bytes | Section tag |
| 4 | u32 | 0 for raw, 1 for LZ. All other values invalid |
| 8 | u64 | Absolute byte offset |
| 16 | u64 | Stored byte length, positive |
| 24 | u64 | Raw byte length, equal to stored for raw sections and strictly greater for LZ |
| 32 | u32 | CRC32C of the raw section |

The first section starts at 32 + 36N. Each section immediately follows
the previous one. The final section ends 40 bytes before EOF. At that point
write the 32 raw bytes of SHA-256 over all preceding bytes, followed by
`HREND` and hex `00 0d 0a`. No trailing data is allowed. CRC32C uses the
reflected Castagnoli polynomial `0x82f63b78`, initial and final XOR
`0xffffffff` (check value `0xe3069283` for ASCII `123456789`).

Every file begins with raw `META`, exactly 32 bytes. It holds the sum of
original text lengths (u64), sum of all raw section lengths including
metadata (u64), three u32 counts of indexed symbol, footprint and device
members in that order, and a reserved u32 zero. Standalone counts are zero.
Only the header, first directory entry, metadata and footer are needed for
a summary. Full reads recompute these totals.

### LZ blocks

There is no shared history between sections. Read a control byte C until
the stored bytes are exhausted. For C below 128, copy the following C + 1
literal bytes. Otherwise read a u16 backward distance, 1 through 65535,
and copy C − 128 + 4 bytes from that distance behind the current output,
one byte at a time, allowing overlap. Reject references before the start,
short input, excess output and any final length mismatch.

The reference writer tries blocks of at least 16 bytes and keeps only a
strict saving. Starting at offset zero it hashes the next little-endian u32
by multiplying by 2654435761 modulo 2^32 and taking the high 16 bits.
Replace that slot with this position and try only the previous position.
A match of at least four bytes within range extends greedily up to 131 bytes.
Skip the whole match without indexing its interior. Otherwise advance one
byte. Emit intervening literals in chunks of 128 followed by the remainder.
Slots start empty.

## Primitive encodings and documents

* U is unsigned little-endian base-128, seven low bits per byte, bit 7
  indicating continuation. Use the shortest representation, at most ten
  bytes. A tenth byte must equal 1. I is U of twice a nonnegative integer
  or twice the magnitude minus one for a negative integer. Both cover the
  full 64-bit domain of their respective types. Counts and indexes use U.
* B is U of 0 or 1. D is the exact little-endian IEEE 754 binary64 bit
  pattern of a finite number. R is a U index into the current string table.
* A string is U byte length then those bytes. Reject NUL, overlong UTF-8,
  surrogates and scalars above U+10FFFF. A string table is U count then
  strings in first-use order, interned by exact bytes, indexed from zero.
* A list is U count followed by that many records. A map is a list of
  (R key, R value) pairs in strictly increasing UTF-8 byte order of keys.

Standalone files have exactly `META`, `STRT` (the string table) and one
payload section. The payload is `TREE` for a sheet or source symbol or
footprint, `SYMS` for a typed symbol, `FPRS` for a typed footprint and
`PROJ` for a project. All records consume their entire payload.

A concrete syntax tree is a stream of U opcodes to the section end. For a
string index i, 16i + 1 emits a bare atom, 16i + 2 a quoted token including
quotes and escapes, and 16i + 3 trivia. For expressions, 4 opens and 5
closes a list. For JSON, 4 through 9 emit `{ } [ ] , :` respectively.
A leading UTF-8 BOM is its own trivia token. Group maximal runs of space,
tab, CR and LF. An expression token starting with semicolon or hash is a
comment up to but excluding CR or LF. A backslash inside quotes consumes
the following byte. Bare atoms end at whitespace, a quote or punctuation.
Require a single balanced expression headed by `kicad_sch`,
`kicad_symbol_lib`, or `footprint` (also `module`), as applicable.
Project JSON must be an object accepted by the strict project parser.
The decoder rechecks the token types and boundaries against the restored text.

## Record layouts in wire order

Names in a group have the type shown before the group. All dimensions in a
symbol are millimetres, angles are degrees. All footprint dimensions are
integer nanometres. There are no omitted defaults.

### Symbol

1. R lib_id, ref_prefix, default_value, default_footprint, description.
2. B is_power. R power_scope. B in_bom, on_board, exclude_from_sim,
   hide_pin_numbers, hide_pin_names. D pin_names_offset_mm.
3. Rectangle list. Each has D start_x, start_y, end_x, end_y, stroke_width
   and R fill_type.
4. Polyline list. Each has a point list of pairs D x, y followed by
   D stroke_width and R fill_type.
5. Pin list. Each has R number, name, electrical_type, graphic_style,
   D at_x, at_y, angle, length, B hide and I unit (signed 32-bit).
6. Map library_metadata.

### Footprint

1. U family (Chip, Sot, Soic, Tssop, Qfp, Qfn, Bga, ThtRadial, ThtAxial,
   PinHeader), U density (Least, Nominal, Most), R name, description, tags,
   reference_prefix, U polarity (None, Pin1Only, PlusMinus, CathodeAnode).
   Enumerations start at zero in the order shown.
2. Dimension pairs body_x, body_y. Each pair has I nominal and I tolerance.
   I body_diameter, body_height. Dimension pairs lead_span_x, lead_span_y,
   lead_length, lead_width, tab_width, tab_length.
3. I pitch, pitch_y, pin_count, pins_x, pins_y (last three signed 32-bit).
   B dual_row_dfn. I ep_width, ep_length. R ep_pad_name. D target_paste_ratio.
4. I ball_diameter, lead_diameter, lead_spacing, fab_tol, place_tol,
   solder_mask_margin, min_mask_bridge, solder_paste_margin, silk_clearance,
   silk_stroke, fab_stroke, courtyard_stroke, courtyard_grid.

### Project

Five maps in order hold settings, netclasses, rules, variants and references.
Any remaining bytes form the optional original JSON syntax tree. References
map project-relative paths using forward slashes to 64 lowercase hexadecimal
SHA-256 digits over the complete referenced file. Absolute paths, colon,
backslash, empty components, dot and dot-dot are forbidden. Extensions are
`.hr`, `.hr_sch`, `.hr_lib`, `.hr_sym` and `.hr_fp`.

### Library

After `META`, raw `INDX` contains U member count (N − 2), then a string name
and U type per member. Names are nonempty and strictly increasing in UTF-8
byte order. Zero-based index i selects directory entry i + 2 directly.

| Type | Tag | Payload after local table |
| ---: | --- | --- |
| 0 | SYMS | Symbol library syntax tree |
| 1 | FPRS | Footprint syntax tree |
| 2 | SYMS | Symbol record |
| 3 | FPRS | Footprint record |
| 4 | DEVS | Device record |

Each member starts with U byte length of its local string table, followed
by that table and the payload. Members compress independently. Listing
validates the directory and index CRC. Lookup checks the whole-file hash,
reads the ordered index and unpacks only the selected member. Use full
verification for all member CRCs and cross-record checks.

A device record holds R symbol_uuid, component_uuid, package_uuid, device_uuid,
part_uuid, manufacturer, mpn, then a nonempty map of pin number to pad name.
Use nonzero lowercase UUIDs with group lengths 8-4-4-4-12. Each UUID belongs
to one layer. Each orderable part occurs once. Parts sharing a device agree
on symbol, component, package and mapping. This is a projection of the
item 602 identity graph. The project snapshot remains responsible for
checking all gates, physical pads, alternates and updates.

## Limits and saving

Default limits are 256 MiB per file, 65,536 sections, 128 MiB per raw
section, 256 MiB total raw bytes, 1,048,576 interned strings, 16 MiB per
string, 256 levels and 8,388,608 nodes. The strict JSON parser also enforces
its own depth limit of 64. A second budget of 256 MiB counts expanded text,
member names and repeated string references, plus 192 bytes per structured
list element and 128 per property. Both budgets use `max_uncompressed_bytes`.
Counts and lengths are checked before reading records. Decode errors throw.

Saves create a unique sibling exclusively, check writes, flush and close,
then replace the target. Windows uses `FlushFileBuffers` and `MoveFileExW`
with replacement and write-through. POSIX uses `fsync` and `rename`.
Failures before replacement leave the previous target intact and attempt
to remove the temporary file. POSIX directory durability after a power loss
depends on the filesystem.

## Size checks on 2026-12-29

The installed KiCad 10 demo inputs were converted and converted back.
Every byte matched. Percentages are native file bytes divided by original
bytes, including all headers and checksums. These are size checks only.

| Demo | Sheet bytes | Native | % | Project bytes | Native | % |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| pic_programmer | 243060 | 43243 | 17.79 | 18618 | 8580 | 46.08 |
| video | 121543 | 36812 | 30.29 | 19752 | 9123 | 46.19 |
| interf_u | 387543 | 136211 | 35.15 | 16902 | 7830 | 46.33 |
| complex_hierarchy | 72782 | 14014 | 19.25 | 19735 | 8978 | 45.49 |

Packing all 71 symbol and footprint files in the demo folder
`cm5_minima/CM5IO.pretty` took 405629 bytes for 761553 input bytes (53.26%).
All files matched after extraction. Set `KR_ASSET_DEMOS` to the installed
demo directory to include the four sheet and project checks in CTest.
