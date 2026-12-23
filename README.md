# JAM / UNJAM

This repository contains the original DOS JAM/UNJAM releases (May/96 and
Aug/96), their documentation, the JAMKIT package, and MSVC6-portable C
sources for the two command-line tools.

## Repository layout

```
MAY96/
  BIN/                 original May/96 DOS binaries (PKLITE-compressed)
    JAM.COM
    UNJAM.COM
  SRC/                 full May/96 source port (header, encryption, copy mode)
    JAM.C
    UNJAM.C
    REFERENCE/         original May/96 sources without header/encryption
      JAM0.C
      UNJAM0.C
  MSVC6/               Visual C++ 6.0 workspace/projects and NMAKE makefile
    MAY96.dsw
    JAM.dsp
    UNJAM.dsp
    Makefile
    build.bat

AUG96/
  BIN/                 original Aug/96 DOS binaries (uncompressed Turbo C .COM)
    JAM.COM
    UNJAM.COM
  LST/                 IDA disassembly listings of the Aug/96 binaries
    JAM.lst
    UNJAM.lst
  SRC/                 full Aug/96 source reconstructed from the listings
    JAM.C
    UNJAM.C
    REFERENCE/         previous partial Aug/96 decoder port
      UNJAM0-aug96.c
  MSVC6/               Visual C++ 6.0 workspace/projects and NMAKE makefile
    AUG96.dsw
    JAM.dsp
    UNJAM.dsp
    Makefile
    build.bat

SOURCE/
  SOURCE.DOC           algorithm documentation
  CRYPTION.DOC         encryption and password-CRC documentation

JAMKIT/
  COMP.C               example compressor (ported to MSVC6)
  DECOMP.C             example decompressor (ported to MSVC6)
  JAMKIT.DOC           JAMKIT interface documentation
  JAMKITS.LIB          original 16-bit Borland small-model library
  JAMKITT.LIB          original 16-bit Borland tiny-model library

JAM.DOC                original JAM/UNJAM manual
THANKS.TXT             original acknowledgements
```

## Formats and versions

May/96 and Aug/96 are **not compatible with each other**.  Use the matching
JAM/UNJAM pair for each format:

* `MAY96/SRC/JAM.C` + `MAY96/SRC/UNJAM.C` implement the May/96 format.
* `AUG96/SRC/JAM.C` + `AUG96/SRC/UNJAM.C` implement the Aug/96 format.
  The Aug/96 version adds the adaptive code/complement selection before the
  code refiner, reconstructed from `AUG96/LST/*.lst`.

Both source ports implement the complete documented legacy file format:

* 3-byte header: flag byte (copy bit and encryption bit), then the 16-bit
  password CRC (or zero when not encrypted).
* Enhanced LZ78 dictionary with 8192 entries and leaf purging/shrinking.
* Code refiner (and the Aug/96 adaptive complement step).
* XOR-style stream encryption with password CRC verification.
* Copy fallback (`Copying ...` / `File incompressible.`) when compressed
  output is not smaller than the input.
* Dynamically sized I/O buffers with the same reduction-on-low-memory
  behaviour (8192 down to 256 bytes).

### Enhanced compression extension

Enhanced support is compiled in only when `JAM_ENHANCED` is defined for
**both** JAM and UNJAM (for example, `cl /DJAM_ENHANCED ...`).  Without the
macro, the enhanced format code is excluded entirely, flag bit `0x04` is
rejected as before, and JAM writes the legacy format.

When built with `JAM_ENHANCED`, enhanced compression is opt-in via the `-e`
option:

```
jam -e <source_file> <target_file> [password]
```

Default `jam` output in either build stays in the legacy May/96/Aug/96
format and can be unpacked by the original DOS UNJAM binaries.  With `-e`,
JAM writes an enhanced compressed stream marked by header flag bit `0x04`:

* A 4-byte little-endian original file length follows the 3-byte header
  (unencrypted, like the rest of the header).
* The LZ78 dictionary/code sequence is unchanged, so dictionary evolution
  matches the original algorithm, but the code stream is entropy-coded with
  an adaptive arithmetic coder using an active-range Laplace model (seen
  symbols use adaptive frequencies; unseen symbols use a uniform rank among
  unseen symbols for the current dictionary range).
* Encryption still applies to the compressed payload bytes following the
  header, using the same XOR scheme.
* Copy fallback keeps the original 3-byte legacy header (flag bit `0x04`
  clear), so incompressible files remain readable by the original UNJAM.
* For inputs up to 64 KiB, enhanced mode also computes the legacy encoding
  and keeps the smaller of the two, preventing small files from growing due
  to the extra 4-byte length field.

The updated UNJAM decodes both the original May/96/Aug/96 streams and the
enhanced stream.  Existing compressed files remain compatible.  Enhanced
files (flag `0x04`) are rejected as `Not a jammed file.` by the original DOS
UNJAM binaries, so they require the updated UNJAM; default `jam` output
does not have this limitation.

The DOS `.COM` self-check compared a CRC stored in the last two bytes of the
executable.  A Win32 `.EXE` does not carry that trailing CRC, so the
self-check is disabled by default in the MSVC6 builds.  The code is still
present behind `JAM_SELFCHECK` in both source files for builds that append
the two-byte checksum.

## Building with Microsoft Visual C++ 6.0

Each version has its own Visual C++ 6.0 workspace (`.dsw`), two projects
(`JAM.dsp` and `UNJAM.dsp`) and an NMAKE makefile.

From a Visual Studio 6.0 command prompt (or after running `VCVARS32.BAT`):

```
cd MAY96\MSVC6
nmake /f Makefile

cd ..\..\AUG96\MSVC6
nmake /f Makefile
```

Or run `build.bat` in either `MSVC6` directory.  The makefiles write the
Win32 console executables to:

```
MAY96\BIN\WIN32\JAM.EXE
MAY96\BIN\WIN32\UNJAM.EXE
AUG96\BIN\WIN32\JAM.EXE
AUG96\BIN\WIN32\UNJAM.EXE
```

The sources use only C89-compatible constructs and standard C library I/O,
so they also compile with other C compilers.

Usage:

```
jam <source_file> <target_file> [password]
jam -e <source_file> <target_file> [password]
unjam <compressed_file> <new_file> [password]
```

Without `-e`, `jam` writes the legacy format compatible with the original
DOS UNJAM.  With `-e` (available in builds with `JAM_ENHANCED`), it writes
the enhanced compressed format, which is read by the updated UNJAM built
with `JAM_ENHANCED`.

## JAMKIT

The JAMKIT example sources (`COMP.C`, `DECOMP.C`) were updated to strict C
suitable for MSVC6 (explicit prototypes, `int main`, proper returns).  The
`.LIB` files in `JAMKIT` are original 16-bit Borland Turbo C libraries and
are not linkable with 32-bit MSVC6; the JAMKIT library implementation is not
included in this repository.  The complete command-line implementations in
`MAY96/SRC` and `AUG96/SRC` do not depend on those libraries.
