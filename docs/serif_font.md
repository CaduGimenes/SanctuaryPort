# Design note: a serif UI font (GitHub #88)

Status: assessed, not implemented. There is a workable path, but it is larger than an opt-in switch.

## How the game draws text
- The fonts are `Font\*.fnt` entries in `CPKs/ClientCommon.cpk` (there are none in the language
  packs or the update): `SansSerif.fnt` (the body/UI font, built from Blizzard Global),
  `ExocetLight.fnt` (headings), `Serif.fnt`, `Script.fnt` and `Axe Bad Data.fnt`.
- A `.fnt` is **not** a TrueType file. It keeps the source font's name, then pre-rendered glyph
  pages: 256×256 one-byte-per-pixel atlases (64 KiB each, format 0x17), each with its glyph count,
  and a glyph table. `SansSerif.fnt` has 11 sizes on 24 pages; `ExocetLight.fnt` has 14 sizes on
  40 pages.
- The game picks a font set by render height (only the 1080p and 2160p sets ship; the "Text Size"
  patches of #75/#77 handle the heights between and below).

## Why the quick swap does not work
The game already ships a serif font, `Serif.fnt` (`D3Serif_zhTW`), but it only has 2 sizes on 4
pages and covers far fewer glyphs than `SansSerif.fnt`. Pointing the UI at it would leave sizes and
characters (accents, Cyrillic, Polish, Turkish...) with nothing to draw. The size problems of #75
and #77 showed what happens then: text that disappears or is scaled badly.

## Path that would work: redraw the glyph pages
The GPU core can already replace a game texture when it is uploaded, keyed by the CRC32 of the
original texture's bytes (`SANCTUARY_GLYPH_ATLAS`, `texture_cache.cpp` PatchGlyphs; used today for
the Xbox button icons, `scripts/d3_glyphs.py`). A serif option could reuse it:

1. Parse the `SansSerif.fnt` glyph table (code point, size, page, cell rectangle, bearing,
   advance). This format still has to be reverse-engineered; the page records are understood.
2. Render each glyph from a freely licensed serif TTF into the same cell, at the same pixel size and
   baseline, with Pillow (FreeType), and keep the original advances. The layout and line breaks then
   stay exactly as they are, so nothing in the UI moves or overflows.
3. Write the pages as `.spg` files keyed by each original page's CRC, cached in `out/glyphs/` like
   the button icons. They are built on the player's machine; nothing of the game goes into the repo.
4. Add a launcher switch ("Serif UI font"), translated, which is off by default.

**Font license**: the repo ships only `gpu/third_party/fonts/DejaVuSans.ttf`. **DejaVu Serif** is
under the same license (Bitstream Vera / DejaVu, free to redistribute) and covers Latin, Greek and
Cyrillic, so it could sit next to it. Noto Serif (OFL) is the other choice. CJK text would keep
its current font.

**Trade-off**: keeping the sans font's advances means a serif drawn with sans spacing. That reads
fine at UI sizes, but it is not a true typeset serif. Proper spacing would mean rewriting the
`.fnt` itself and serving a changed `ClientCommon.cpk` entry, which the mod overlay cannot do today
(it replaces whole files).

## Effort
About 2–3 days: the glyph table (1 day), rendering and page packing with tests (1 day), and checks in
game at 1080p, 1440p and 2160p in a few languages (0.5–1 day).
