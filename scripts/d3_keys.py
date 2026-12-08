"""Keyboard and mouse keys for Diablo III's button icons (GitHub #114).

With glyph_style = keyboard the game's prompts and HUD show the player's own keys instead of the
PlayStation buttons: build() draws a keycap with the label of the key each PS4 button is on
(SANCTUARY_KEY_MAP over the runtime's defaults, src/runtime_pad.c) into that button's cells of the
PS4 button atlas (2DUIFontIcons_PS4.tex) and over the prompt above people and objects
(Console_Button_PS3_X.tex), as glyph files (.spg) for the GPU core (SANCTUARY_GLYPH_ATLAS, see
d3_glyphs.py). The mouse buttons get a small mouse with the button lit.

Everything is drawn here from scratch with a 5x7 pixel font of the port's own, supersampled; nothing
of the game's art is used, only the CRC32 of its two textures (so only those change). The icons
follow the map the game starts with: a key changed in the launcher shows from the next start.
"""
import json
import struct
from pathlib import Path

import d3_cpk
import d3_glyphs

VERSION = 1

# The runtime's own keys (src/runtime_pad.c key_map); SANCTUARY_KEY_MAP holds the launcher's changes.
RUNTIME_KEYS = {
    'cross': 'Space', 'circle': 'Left Shift', 'square': 'E', 'triangle': 'Q', 'l1': '1', 'r1': '3',
    'l2': 'R', 'r2': 'F', 'l3': 'Z', 'r3': 'C', 'options': 'Return', 'touchpad_left': 'Tab',
    'touchpad_right': 'Backspace', 'up': 'I', 'down': 'K', 'left': 'J', 'right': 'L',
    'move_up': 'W', 'move_down': 'S', 'move_left': 'A', 'move_right': 'D',
    'look_up': 'Up', 'look_down': 'Down', 'look_left': 'Left', 'look_right': 'Right',
}
ALIASES = {'touchpad': 'touchpad_left'}

# Cells of the PS4 atlas (x, y, w, h; multiples of 4) and what is drawn there: one key ('key',
# button), two keys side by side ('pair', a, b), or a stick's four keys as a WASD cluster ('stick',
# up, left, down, right). The face, shoulder and menu cells are d3_glyphs.ATLAS_CELLS'.
ATLAS_CELLS = [
    ((4, 616, 60, 60), ('key', 'triangle')),
    ((72, 616, 60, 60), ('key', 'cross')),
    ((140, 616, 60, 60), ('key', 'square')),
    ((72, 344, 60, 60), ('key', 'circle')),
    ((152, 764, 36, 36), ('key', 'triangle')),   # hint bar
    ((16, 832, 36, 36), ('key', 'cross')),
    ((84, 832, 36, 36), ('key', 'square')),
    ((148, 828, 44, 44), ('key', 'circle')),
    ((68, 688, 68, 52), ('key', 'l1')),
    ((136, 688, 68, 52), ('key', 'r1')),
    ((0, 748, 68, 68), ('key', 'l2')),
    ((68, 748, 68, 68), ('key', 'r2')),
    ((8, 892, 52, 56), ('key', 'l1')),           # shoulder names as text
    ((76, 892, 52, 56), ('key', 'r1')),
    ((144, 892, 52, 56), ('key', 'l2')),
    ((8, 960, 52, 56), ('key', 'r2')),
    ((4, 16, 116, 36), ('key', 'options')),
    ((124, 12, 124, 44), ('key', 'options')),    # framed
    ((0, 80, 124, 44), ('key', 'touchpad_right')),  # SHARE: the port's Back/View, the right click
    ((0, 280, 68, 52), ('key', 'touchpad_left')),
    ((68, 280, 68, 52), ('key', 'touchpad_right')),
    ((140, 272, 60, 64), ('key', 'l3')),
    ((4, 680, 60, 64), ('key', 'r3')),
    ((128, 68, 60, 64), ('stick', 'move_up', 'move_left', 'move_down', 'move_right')),
    ((4, 204, 60, 64), ('stick', 'look_up', 'look_left', 'look_down', 'look_right')),
    ((4, 140, 60, 60), ('pair', 'up', 'down')),
    ((72, 140, 60, 60), ('pair', 'left', 'right')),
    ((140, 140, 60, 60), ('key', 'up')),
    ((72, 208, 60, 60), ('key', 'left')),
    ((140, 208, 60, 60), ('key', 'down')),
    ((4, 344, 60, 60), ('key', 'right')),
]
PROMPT_SIZE = 48

FILL = (26, 24, 22)
RIM = (150, 142, 128)
INK = (240, 234, 220)
LIT = (232, 178, 60)     # the pressed mouse button
SS = 4                   # supersampling per axis

# 5x7 pixel font, the port's own: seven rows of five, '#' is ink. ^ v < > are the arrow keys.
FONT_ROWS = {
    'A': ' ### |#   #|#   #|#####|#   #|#   #|#   #', 'B': '#### |#   #|#   #|#### |#   #|#   #|#### ',
    'C': ' ### |#   #|#    |#    |#    |#   #| ### ', 'D': '#### |#   #|#   #|#   #|#   #|#   #|#### ',
    'E': '#####|#    |#    |#### |#    |#    |#####', 'F': '#####|#    |#    |#### |#    |#    |#    ',
    'G': ' ### |#   #|#    |# ###|#   #|#   #| ####', 'H': '#   #|#   #|#   #|#####|#   #|#   #|#   #',
    'I': ' ### |  #  |  #  |  #  |  #  |  #  | ### ', 'J': '  ###|   # |   # |   # |   # |#  # | ##  ',
    'K': '#   #|#  # |# #  |##   |# #  |#  # |#   #', 'L': '#    |#    |#    |#    |#    |#    |#####',
    'M': '#   #|## ##|# # #|#   #|#   #|#   #|#   #', 'N': '#   #|##  #|# # #|#  ##|#   #|#   #|#   #',
    'O': ' ### |#   #|#   #|#   #|#   #|#   #| ### ', 'P': '#### |#   #|#   #|#### |#    |#    |#    ',
    'Q': ' ### |#   #|#   #|#   #|# # #|#  # | ## #', 'R': '#### |#   #|#   #|#### |# #  |#  # |#   #',
    'S': ' ####|#    |#    | ### |    #|    #|#### ', 'T': '#####|  #  |  #  |  #  |  #  |  #  |  #  ',
    'U': '#   #|#   #|#   #|#   #|#   #|#   #| ### ', 'V': '#   #|#   #|#   #|#   #|#   #| # # |  #  ',
    'W': '#   #|#   #|#   #|# # #|# # #|# # #| # # ', 'X': '#   #|#   #| # # |  #  | # # |#   #|#   #',
    'Y': '#   #|#   #| # # |  #  |  #  |  #  |  #  ', 'Z': '#####|    #|   # |  #  | #   |#    |#####',
    '0': ' ### |#   #|#  ##|# # #|##  #|#   #| ### ', '1': '  #  | ##  |  #  |  #  |  #  |  #  | ### ',
    '2': ' ### |#   #|    #|   # |  #  | #   |#####', '3': '#####|   # |  #  |   # |    #|#   #| ### ',
    '4': '   # |  ## | # # |#  # |#####|   # |   # ', '5': '#####|#    |#### |    #|    #|#   #| ### ',
    '6': '  ## | #   |#    |#### |#   #|#   #| ### ', '7': '#####|    #|   # |  #  | #   | #   | #   ',
    '8': ' ### |#   #|#   #| ### |#   #|#   #| ### ', '9': ' ### |#   #|#   #| ####|    #|   # | ##  ',
    '=': '     |     |#####|     |#####|     |     ', ',': '     |     |     |     | ##  |  #  | #   ',
    '-': '     |     |     |#####|     |     |     ', '+': '     |  #  |  #  |#####|  #  |  #  |     ',
    '.': '     |     |     |     |     | ##  | ##  ', '/': '    #|    #|   # |  #  | #   |#    |#    ',
    '\\': '#    |#    | #   |  #  |   # |    #|    #', ';': '     | ##  | ##  |     | ##  |  #  | #   ',
    "'": '  #  |  #  | #   |     |     |     |     ', '`': ' #   |  #  |     |     |     |     |     ',
    '[': ' ### | #   | #   | #   | #   | #   | ### ', ']': ' ### |   # |   # |   # |   # |   # | ### ',
    '*': '     |# # #| ### |#####| ### |# # #|     ', '?': ' ### |#   #|    #|   # |  #  |     |  #  ',
    '^': '  #  | ### |# # #|  #  |  #  |  #  |  #  ', 'v': '  #  |  #  |  #  |  #  |# # #| ### |  #  ',
    '<': '     |  #  | #   |#####| #   |  #  |     ', '>': '     |  #  |   # |#####|   # |  #  |     ',
}
FONT = {ch: [[c == '#' for c in row] for row in rows.split('|')] for ch, rows in FONT_ROWS.items()}

# Labels of SDL key names (lower case) that do not fit as they are.
NAMES = {
    'space': 'SPACE', 'return': 'ENTER', 'keypad enter': 'ENTER', 'tab': 'TAB', 'backspace': 'BKSP',
    'delete': 'DEL', 'insert': 'INS', 'escape': 'ESC', 'home': 'HOME', 'end': 'END', 'pageup': 'PGUP',
    'pagedown': 'PGDN', 'capslock': 'CAPS', 'numlock': 'NUM', 'scrolllock': 'SCRL', 'pause': 'PAUSE',
    'application': 'MENU', 'up': '^', 'down': 'v', 'left': '<', 'right': '>', 'left shift': 'SHIFT',
    'right shift': 'SHIFT', 'left ctrl': 'CTRL', 'right ctrl': 'CTRL', 'left alt': 'ALT',
    'right alt': 'ALT', 'left gui': 'WIN', 'right gui': 'WIN', 'equals': '=', 'comma': ',',
    'mouse back': 'M4', 'mouse forward': 'M5', 'wheel up': 'WH^', 'wheel down': 'WHv',
}
MOUSE = {'mouse left': 'left', 'mouse right': 'right', 'mouse middle': 'middle'}


def key_map(spec):
    """The keys of each PS4 button and stick direction (names, main key first) after SANCTUARY_KEY_MAP
    `spec` over the runtime's defaults, as the runtime reads it (apply_button_map)."""
    keys = {button: [name] for button, name in RUNTIME_KEYS.items()}
    for entry in (spec or '').split(','):
        if '=' not in entry:
            continue
        button, names = (part.strip() for part in entry.split('=', 1))
        button = ALIASES.get(button.lower(), button.lower())
        if button not in keys and button not in ('wheel_cw', 'wheel_ccw', 'evade_mod'):
            continue
        if names.lower() == 'none':
            keys[button] = []
            continue
        found = [name.strip() for name in names.split('|') if name.strip()]
        if found:
            keys[button] = found
    return keys


def label(name):
    """('mouse', side) for a mouse button, else ('text', what the keycap says)."""
    low = ' '.join(name.lower().split())
    if low in MOUSE:
        return 'mouse', MOUSE[low]
    if low in NAMES:
        return 'text', NAMES[low]
    if low.startswith('keypad '):
        return 'text', 'KP' + name.split(' ', 1)[1].strip().upper()[:3]
    text = ''.join(ch for ch in name.upper() if ch in FONT)
    return 'text', text[:5] or '?'


class Canvas:
    """Coverage-supersampled RGBA drawing of w x h texels (SS x SS samples each)."""

    def __init__(self, w, h):
        self.w, self.h = w, h
        self.px = [[(0, 0, 0, 0)] * (w * SS) for _ in range(h * SS)]

    def fill(self, inside, colour, alpha=255):
        """Paints colour on every sample (sx, sy, in texels) where inside(sx, sy)."""
        for y in range(self.h * SS):
            fy = (y + 0.5) / SS
            row = self.px[y]
            for x in range(self.w * SS):
                if inside((x + 0.5) / SS, fy):
                    row[x] = colour + (alpha,)

    def texels(self):
        """Rows of RGBA texels: the samples averaged (alpha-weighted colour)."""
        out = []
        for ty in range(self.h):
            line = []
            for tx in range(self.w):
                acc = [0, 0, 0, 0]
                for y in range(ty * SS, ty * SS + SS):
                    for r, g, b, a in self.px[y][tx * SS:tx * SS + SS]:
                        acc[0] += r * a
                        acc[1] += g * a
                        acc[2] += b * a
                        acc[3] += a
                a = acc[3]
                line.append((acc[0] // a, acc[1] // a, acc[2] // a, a // (SS * SS)) if a else (0, 0, 0, 0))
            out.append(line)
        return out


def _rounded(x0, y0, x1, y1, r):
    def inside(x, y):
        if not (x0 <= x <= x1 and y0 <= y <= y1):
            return False
        cx = min(max(x, x0 + r), x1 - r)
        cy = min(max(y, y0 + r), y1 - r)
        return (x - cx) ** 2 + (y - cy) ** 2 <= r * r
    return inside


def text_size(text):
    return 6 * len(text) - 1, 7


def draw_text(canvas, text, cx, cy, max_w, max_h):
    """The text centred on (cx, cy), as large as fits max_w x max_h (font pixels may be fractional)."""
    cols, rows = text_size(text)
    scale = min(max_w / cols, max_h / rows)
    if scale >= 2:  # whole texels per font pixel stay sharp
        scale = int(scale)
        x0, y0 = round(cx - cols * scale / 2), round(cy - rows * scale / 2)
    else:
        x0, y0 = cx - cols * scale / 2, cy - rows * scale / 2

    def inside(x, y):
        col, row = int((x - x0) // scale), int((y - y0) // scale)
        if not (0 <= row < rows and 0 <= col < cols) or col % 6 == 5:
            return False
        glyph = FONT.get(text[col // 6])
        return bool(glyph and glyph[row][col % 6])
    canvas.fill(inside, INK)


def draw_mouse(canvas, side, x0, y0, x1, y1):
    """A mouse in the box, its `side` button lit."""
    h = y1 - y0
    mw, mh = h * 0.62, h * 0.9
    mx0, my0 = (x0 + x1) / 2 - mw / 2, y0 + (h - mh) / 2
    mx1, my1 = mx0 + mw, my0 + mh
    line = max(1.0, h * 0.07)
    split = my0 + mh * 0.42
    mid = (mx0 + mx1) / 2
    canvas.fill(_rounded(mx0, my0, mx1, my1, mw / 2), INK)
    canvas.fill(_rounded(mx0 + line, my0 + line, mx1 - line, my1 - line, mw / 2 - line), FILL)
    canvas.fill(lambda x, y: mx0 <= x <= mx1 and abs(y - split) <= line / 2, INK)
    canvas.fill(lambda x, y: abs(x - mid) <= line / 2 and my0 <= y <= split, INK)
    body = _rounded(mx0 + line, my0 + line, mx1 - line, my1 - line, mw / 2 - line)
    if side == 'left':
        canvas.fill(lambda x, y: body(x, y) and x < mid - line / 2 and y < split - line / 2, LIT)
    elif side == 'right':
        canvas.fill(lambda x, y: body(x, y) and x > mid + line / 2 and y < split - line / 2, LIT)
    else:
        wheel = _rounded(mid - line * 1.2, my0 + mh * 0.12, mid + line * 1.2, my0 + mh * 0.34, line * 1.2)
        canvas.fill(wheel, LIT)


def draw_key(canvas, name, x0, y0, x1, y1):
    """A keycap with the key's label (or mouse) filling the box (texel coordinates)."""
    w, h = x1 - x0, y1 - y0
    rim = max(1.0, min(w, h) * 0.06)
    radius = min(w, h) * 0.22
    canvas.fill(_rounded(x0, y0, x1, y1, radius), RIM)
    canvas.fill(_rounded(x0 + rim, y0 + rim, x1 - rim, y1 - rim, max(0.5, radius - rim)), FILL, 240)
    kind, what = label(name)
    pad = rim + min(w, h) * 0.12
    if kind == 'mouse':
        draw_mouse(canvas, what, x0 + pad, y0 + pad * 0.7, x1 - pad, y1 - pad * 0.7)
    else:
        draw_text(canvas, what, (x0 + x1) / 2, (y0 + y1) / 2, w - 2 * pad, min(h - 2 * pad, h * 0.5))


def draw_cell(w, h, what, keys):
    """RGBA rows of a w x h cell drawing `what` (see ATLAS_CELLS) with `keys`, or None when one of
    its buttons has no key (the game's icon stays)."""
    names = [keys.get(button) for button in what[1:]]
    if not all(names):
        return None
    names = [n[0] for n in names]
    canvas = Canvas(w, h)
    m = 2
    if what[0] == 'key':
        main = names[0]
        if label(main)[0] == 'text' and len(label(main)[1]) <= 2 and abs(w - h) > 8:
            side = min(w, h) - 2 * m   # a one-letter key on a wide cell stays square
            x0, y0 = (w - side) / 2, (h - side) / 2
            draw_key(canvas, main, x0, y0, x0 + side, y0 + side)
        else:
            draw_key(canvas, main, m, m, w - m, h - m)
    elif what[0] == 'pair':
        side = min((w - 2 * m - 2) / 2, h - 2 * m)
        y0 = (h - side) / 2
        draw_key(canvas, names[0], m, y0, m + side, y0 + side)
        draw_key(canvas, names[1], w - m - side, y0, w - m, y0 + side)
    else:  # stick: up above, left down right below
        side = min((w - 2 * m - 4) / 3, (h - 2 * m - 2) / 2)
        top = (h - 2 * side - 2) / 2
        left = (w - 3 * side - 4) / 2
        up, lft, down, rgt = names
        draw_key(canvas, up, left + side + 2, top, left + 2 * side + 2, top + side)
        for i, name in enumerate((lft, down, rgt)):
            x = left + i * (side + 2)
            draw_key(canvas, name, x, top + side + 2, x + side, top + 2 * side + 2)
    return canvas.texels()


def bc3(rows, w, h):
    """BC3 blocks (row by row) of RGBA rows."""
    out = bytearray()
    for by in range(h // 4):
        for bx in range(w // 4):
            texels = [rows[by * 4 + i // 4][bx * 4 + i % 4] for i in range(16)]
            if all(t[3] == 0 for t in texels):
                out += bytes(16)
            else:
                out += d3_glyphs.encode_bc3_block(texels)
    return bytes(out)


def atlas_cells(keys):
    out = []
    for (x, y, w, h), what in ATLAS_CELLS:
        rows = draw_cell(w, h, what, keys)
        if rows is not None:
            out.append((x, y, w, h, bc3(rows, w, h)))
    return out


def prompt_texels(keys):
    """48x48 A1R5G5B5 texels of the prompt over people and objects (the cross's key), or None."""
    rows = draw_cell(PROMPT_SIZE, PROMPT_SIZE, ('key', 'cross'), keys)
    if rows is None:
        return None
    out = bytearray(PROMPT_SIZE * PROMPT_SIZE * 2)
    for y, row in enumerate(rows):
        for x, (r, g, b, a) in enumerate(row):
            value = (a >= 128) << 15 | (r >> 3) << 10 | (g >> 3) << 5 | b >> 3
            struct.pack_into('<H', out, (y * PROMPT_SIZE + x) * 2, value)
    return bytes(out)


def build(game, out_dir, spec):
    """Glyph files with the keys of SANCTUARY_KEY_MAP `spec`, or [] when the game has no button
    atlas. Cached in out_dir (rebuilt when the archive or the map changes)."""
    archive = d3_glyphs.find_archive(game)
    if not archive:
        return []
    out_dir = Path(out_dir)
    stat = archive.stat()
    keys = key_map(spec)
    stamp = {'version': VERSION, 'archive': str(archive.resolve()), 'size': stat.st_size,
             'mtime': int(stat.st_mtime), 'keys': keys}
    files = [out_dir / 'd3_keys_atlas.spg', out_dir / 'd3_keys_prompt.spg']
    try:
        if json.loads((out_dir / 'keys_stamp.json').read_text()) == stamp:
            return [f for f in files if f.is_file()]
    except (OSError, ValueError):
        pass
    with d3_cpk.Archive(archive) as cpk:
        pw, ph, ps4 = d3_glyphs.texture(cpk.read(d3_glyphs.TEXTURES['ps4_atlas']))
        qw, qh, prompt = d3_glyphs.texture(cpk.read(d3_glyphs.TEXTURES['ps_prompt']))
    out_dir.mkdir(parents=True, exist_ok=True)
    made = {}
    if (pw, ph) == (256, 1024):
        made[files[0]] = d3_glyphs.spg(pw, ph, d3_glyphs.BC3, ps4, atlas_cells(keys))
    texels = prompt_texels(keys) if (qw, qh) == (PROMPT_SIZE, PROMPT_SIZE) else None
    if texels:
        made[files[1]] = d3_glyphs.spg(qw, qh, d3_glyphs.A1R5G5B5, prompt, [(0, 0, qw, qh, texels)])
    for path in files:
        if path in made:
            path.write_bytes(made[path])
        elif path.exists():
            path.unlink()
    (out_dir / 'keys_stamp.json').write_text(json.dumps(stamp))
    return [f for f in files if f in made]

