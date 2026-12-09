import paths  # noqa: F401 (puts scripts/ on sys.path)
import os
import struct
import tempfile
import unittest
from pathlib import Path

import d3_glyphs
import d3_keys

GAME = Path(os.environ.get('SANCTUARY_GAME_DIR', Path.home() / 'Games/PS4/CUSA00243'))
# What the launcher sends with its own defaults (KEY_DEFAULTS against the runtime's keys).
LAUNCHER = ('square=Mouse Left,triangle=Mouse Right,l1=Q,r1=E,r2=Mouse Forward,r3=X,options=Tab,'
            'touchpad_left=P,touchpad_right=Escape,up=1,right=2,down=3,left=4')


class KeyMap(unittest.TestCase):
    def test_runtime_defaults(self):
        keys = d3_keys.key_map('')
        self.assertEqual(keys['cross'], ['Space'])
        self.assertEqual(keys['options'], ['Return'])
        self.assertEqual(keys['look_up'], ['Up'])

    def test_launcher_map_over_the_defaults(self):
        keys = d3_keys.key_map(LAUNCHER)
        self.assertEqual(keys['square'], ['Mouse Left'])
        self.assertEqual(keys['cross'], ['Space'])
        self.assertEqual(keys['up'], ['1'])

    def test_alternatives_none_and_aliases(self):
        keys = d3_keys.key_map('cross=K|Space, circle = None,touchpad=F5,bogus=Q,square=')
        self.assertEqual(keys['cross'], ['K', 'Space'])
        self.assertEqual(keys['circle'], [])
        self.assertEqual(keys['touchpad_left'], ['F5'])
        self.assertEqual(keys['square'], ['E'])  # an empty entry keeps the default, as the runtime does
        self.assertNotIn('bogus', keys)


class Labels(unittest.TestCase):
    def test_labels(self):
        self.assertEqual(d3_keys.label('q'), ('text', 'Q'))
        self.assertEqual(d3_keys.label('Left Shift'), ('text', 'SHIFT'))
        self.assertEqual(d3_keys.label('Equals'), ('text', '='))
        self.assertEqual(d3_keys.label('Up'), ('text', '^'))
        self.assertEqual(d3_keys.label('Keypad 5'), ('text', 'KP5'))
        self.assertEqual(d3_keys.label('F12'), ('text', 'F12'))
        self.assertEqual(d3_keys.label('Mouse Right'), ('mouse', 'right'))

    def test_every_label_char_is_in_the_font(self):
        for text in d3_keys.NAMES.values():
            self.assertTrue(all(ch in d3_keys.FONT for ch in text), text)
        for glyph in d3_keys.FONT.values():
            self.assertEqual(len(glyph), 7)
            self.assertTrue(all(len(row) == 5 for row in glyph))


class Cells(unittest.TestCase):
    def test_cells_fit_the_atlas(self):
        for (x, y, w, h), what in d3_keys.ATLAS_CELLS:
            self.assertEqual((x % 4, y % 4, w % 4, h % 4), (0, 0, 0, 0))
            self.assertLessEqual(x + w, 256)
            self.assertLessEqual(y + h, 1024)

    def test_a_key_is_drawn_centred(self):
        rows = d3_keys.draw_cell(36, 36, ('key', 'cross'), d3_keys.key_map(''))
        self.assertEqual((len(rows), len(rows[0])), (36, 36))
        self.assertEqual(rows[0][0][3], 0)          # transparent corner
        self.assertEqual(rows[18][2][3], 255)       # the cap's rim
        self.assertTrue(any(t[0] > 200 for t in rows[18]))  # ink of the label

    def test_a_button_without_key_keeps_the_game_icon(self):
        keys = d3_keys.key_map('cross=None')
        self.assertIsNone(d3_keys.draw_cell(36, 36, ('key', 'cross'), keys))
        self.assertIsNone(d3_keys.prompt_texels(keys))

    def test_prompt_is_48x48_a1r5g5b5(self):
        data = d3_keys.prompt_texels(d3_keys.key_map(''))
        self.assertEqual(len(data), 48 * 48 * 2)
        self.assertEqual(struct.unpack_from('<H', data, 0)[0] >> 15, 0)
        self.assertEqual(struct.unpack_from('<H', data, (24 * 48 + 24) * 2)[0] >> 15, 1)

    def test_bc3_of_a_transparent_block_is_zero(self):
        rows = [[(0, 0, 0, 0)] * 4 for _ in range(4)]
        self.assertEqual(d3_keys.bc3(rows, 4, 4), bytes(16))


class Build(unittest.TestCase):
    def test_no_archive_no_files(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(d3_keys.build(tmp, Path(tmp) / 'out', ''), [])

    @unittest.skipUnless((GAME / 'CPKs' / 'ClientCommon.cpk').is_file(), 'needs the Diablo III dump')
    def test_from_the_game(self):
        with tempfile.TemporaryDirectory() as tmp:
            files = d3_keys.build(GAME, Path(tmp), LAUNCHER)
            self.assertEqual([f.name for f in files], ['d3_keys_atlas.spg', 'd3_keys_prompt.spg'])
            atlas = files[0].read_bytes()
            self.assertEqual(atlas[:4], b'SPG2')
            self.assertEqual(struct.unpack_from('<III', atlas, 4), (256, 1024, d3_glyphs.BC3))
            self.assertEqual(struct.unpack_from('<I', atlas, 24)[0], len(d3_keys.ATLAS_CELLS))
            stamp = files[0].stat().st_mtime_ns
            self.assertEqual(d3_keys.build(GAME, Path(tmp), LAUNCHER), files)  # cached
            self.assertEqual(files[0].stat().st_mtime_ns, stamp)
            d3_keys.build(GAME, Path(tmp), LAUNCHER + ',cross=K')  # another map draws again
            self.assertNotEqual(files[0].read_bytes(), atlas)


if __name__ == '__main__':
    unittest.main()
