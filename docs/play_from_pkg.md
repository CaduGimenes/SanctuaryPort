# Design note: play straight from the PKG files (GitHub #57)

Status: assessed, not implemented. Extracting stays the only install mode for now.

## What the read path looks like

A fake PKG (fPKG) holds the game as nested images. The launcher's installer
(`launcher-rust/src/core/pkg_install.rs`) already walks all of them:

1. **PKG → outer PFS image**: AES-128-XTS in 4 KiB sectors. For fPKGs the keys are derived from the
   content id and the all-zero passcode (`ekpfs`, `xts_keys`), so no console keys are needed.
   Retail PKGs (real encryption) are out of scope.
2. **Outer PFS → `uroot/pfs_image.dat`**: a file made of outer-PFS blocks (usually contiguous).
3. **`pfs_image.dat` → inner PFS**: a PFSC image of 64 KiB sectors. Each one is either stored or
   a zlib stream (`Pfsc::sector`).
4. **Inner PFS → game files**: an inode table and file block lists (`Pfs::block_list`, `walk`).

All of these are random access: every 64 KiB block of a game file maps to one PFSC sector at a known
offset and size in the PKG. That means a pread on a game file needs at most one 64 KiB read
from the PKG, decrypting 16 XTS sectors, and possibly one inflate.

## What would have to change

### Launcher (Rust): a "link install" mode
- Extract only the small files (`eboot.bin`, `sce_module/`, `sce_sys/`, `Data/`, about 25 MB). The
  launcher scripts and the loader read these directly from disk (prepare.py, link_libc.py,
  link_modules.py, patches.py, content_profile.py).
- For every large file (the `CPKs/*.cpk`, 20+ GB), write a small index instead: the PKG path, the
  file size and, for each 64 KiB block, the PKG offset, the stored length and whether it is zlib.
  The XTS keys can either be written to the index or derived again at start (cheap).
- Re-check the PKG's size and modification time at every start, so a moved or replaced PKG gives a
  clear message instead of garbage reads.

### Runtime (C, `src/runtime_file.c`): a second file kind
- Today a guest descriptor is always a host fd (`File.host`). `do_read`, `do_pread`, `do_lseek`,
  `do_fstat` and `do_stat` would need a branch for "PKG-backed" files: position, size from the
  index, and a small cache of decoded 64 KiB blocks per file (the game reads CPK sectors of 16 KiB,
  so caching saves 3 of 4 decrypts).
- AES-128 decryption: the C side has no crypto. Every CPU the port supports has AES-NI
  (`_mm_aesdec_si128`), so XTS costs about 100 lines. Inflate: `gpu/third_party/miniz` is already in
  the tree (tinfl).
- `translate()` returns host paths to other modules (NGS2 audio through `ngs2_compat.hpp`, the
  services); those that open CPK-backed files must go through `runtime_file_open` instead.
- The update layer (`SANCTUARY_APP0_LOWER`) and the mod overlay must keep working: an update or mod
  file on disk still wins over the PKG copy.

### Scripts that read the CPKs themselves
`scripts/d3_cpk.py` (used by `d3_glyphs.py`, the language check in run.py and the cosmetics tables)
opens `CPKs/*.cpk` with `open()`. It would need the same index reader in Python, using the same
key derivation as `scripts/pkg_extract.py`.

## Risks
- **Slow drives**: random 64 KiB reads from one 20 GB file on a hard disk are slower than reads from
  the extracted CPKs, and streaming happens during play (zone loads), not only on loading screens.
- **Mods** replace whole CPKs through the overlay folder, which keeps working. A future mod format
  that patches entries inside a CPK would have to understand the PKG-backed files too.
- **Windows**: the CRT `read` path, file sharing modes, and a PKG on an exFAT or network drive.
- **Data safety**: nothing is written into the PKG; the index lives in the port's data folder.

## Effort
About 3–5 days to build and test on Linux (index writer and tests in Rust, the C file kind with
AES-NI XTS and tinfl, the Python reader, launcher option and translations), plus about a day of
Windows testing and hard-disk timing. The space saved is the 20–28 GB extracted copy of the game.
