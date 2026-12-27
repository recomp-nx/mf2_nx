#!/usr/bin/env python3
"""mf2_nx (2026-12-13): the Switch's buttons for Mafia II's button pictures, drawn over the game's GUI atlas at run
time (app/src/cpu/mf2_switch_buttons.cpp).

    python3 tools/switch_buttons.py <output: app/src/cpu/mf2_switch_buttons.inc>
    python3 tools/switch_buttons.py --preview <the game's Default.dds as PNG> <output PNG>

Every controller button picture the game draws is in one texture: base/sds/gui/gui.sds, Default.dds (1024x1024
DXT5, the GUI skin atlas and the HUD's second texture). Its sprites' places (x, y, w, h) are
SLOTS below. Each slot gets an icon of tools/switch_icons/ (made from Kenney's "Nintendo Switch" input prompts, CC0:
black buttons with a white outline and white marks), its drawn part fitted into the slot (the aspect kept, centred).

Writes the C++ include and next to it the PNG it embeds (#embed): one PNG with each icon at each size it is used ("cells", no pixel of the game's), the cells'
places in it, and the slots (which cell each takes). The cells' fully transparent pixels get the colour of the
drawn pixels next to them (so that filtering at their edges does not darken them); a cell's alpha may be scaled
(the greyed L / R: other states of the menus' arrow buttons). --preview draws the cells over the game's atlas.
"""
import io
import os
import sys

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ICONS = os.path.join(HERE, 'switch_icons')

# The cells: name, icon (":no-marks": without the marks inside it), size, alpha, and the box in the cell the icon is fitted into (x, y, w, h; None: the whole
# cell). With input_xbox_layout (the buttons by position, the Switch's B where the Xbox's A is) the runtime takes BonA for
# the A slots, AonB for the B slots and swaps X and Y.
# 2026-12-14, the user ("Buttons are too big ... make them small so bottom part that goes below text has the same size
# as part that is above it"): in the menus' prompts the 51-texel cell is drawn 27 px high, the text's capitals at rows
# 9.4 to 35.9 of the cell; an icon over rows 0 to 45 reaches as far above them as below (9.4 texels), and its right edge
# 6 texels (3 px) short of the text.
ABXY_BOX = (4, 4, 41, 41)
A_BOX = (4, 4, 41, 41)
# 2026-12-16, the user ("your ABXY buttons seem to be too big, you can see white outlines being cutted"; then "look how
# our buttons are not properly adjusted to match boxes"): the HUD's widgets draw only part of the cell (HudWidgets
# Mapping: ControlButtonA..B texels 3..46 x 3..47 of it, ControlXboxA..B 3..46 x 4..46), where the menus' skins draw
# all of it; the boxes were 0..45 / 6..51 x 0..45 (cut), then 37 texels off centre. Now the game's own buttons' box
# (each of the eight A B X Y cells: 41 x 41 at texels 4..44, alpha above 40): the same size and centre.
L_BOX = (0, 0, 38, 41)
# 2026-12-16, the user ("why R trigger is bigger than L"): R had no box (the whole 40-texel cell: 40 x 36, L 38 x 35).
# Now L's size, at the cell's right edge (the game's LB / RB: 0..38 and 1..39).
R_BOX = (2, 0, 38, 41)
# 2026-12-16: ControlXboxStick draws texels 0..39 of its cell's rows (the icon's last row was cut).
STICK_BOX = (0, 0, 40, 39)
# 2026-12-27, the user (the hints' white dot on the D-pad "doesn't always land on the center of given button dpad"):
# HudWidgets draws ControlDpad from texels 819..859 x 54..93 and ControlDirectionDot (970..976 x 96..108) turned around
# its Pivot (0.5142857, 1.214286: 3.6 texels right, 15.79 down) laid on the D-pad's middle. The game's pictures are not
# centred on those points (the D-pad half a texel to the right, the dot 0.4), which its wide round D-pad hides: up was
# right, down 0.9 texel to the left. So the D-pad's icon is centred in the drawn 41 x 40 texels and the dot (our own)
# on its pivot's line, DOT_FAR from the pivot: the middle of an arm's black part (2.5 to 15 of the icon's 40 texels).
DOT_PIVOT = (0.5142857 * 7, 1.214286 * 13)
DOT_FAR = 11.25
DOT_RADIUS = 3.0
CELLS = [
    ('A', 'button_a_black', (51, 51), 1.0, A_BOX),
    ('B', 'button_b_black', (51, 51), 1.0, ABXY_BOX),
    ('X', 'button_x_black', (51, 51), 1.0, ABXY_BOX),
    ('Y', 'button_y_black', (51, 51), 1.0, ABXY_BOX),
    ('Stick', 'stick_plain_black', (40, 41), 1.0, STICK_BOX),
    ('StickL', 'stick_l_black', (40, 41), 1.0, None),
    ('StickR', 'stick_r_black', (40, 41), 1.0, None),
    # 2026-12-16, the user: "remove arrows from both d-pads icons" (both Dpad slots).
    ('Dpad', 'dpad_black:no-marks', (40, 41), 1.0, None),
    ('Plus', 'button_plus_black', (40, 41), 1.0, None),
    ('Minus', 'button_minus_black', (40, 41), 1.0, None),
    ('L', 'button_l_black', (40, 41), 1.0, L_BOX),
    ('R', 'button_r_black', (40, 41), 1.0, R_BOX),
    ('LGrey', 'button_l_black', (40, 41), 0.6, L_BOX),
    ('RGrey', 'button_r_black', (40, 41), 0.6, R_BOX),
    ('ZL', 'button_zl_black', (41, 42), 1.0, None),
    ('ZR', 'button_zr_black', (41, 42), 1.0, None),
    # input_xbox_layout (by position): the game's A slot shows the Switch's B, its B slot the Switch's A, each icon in
    # its slot's box.
    ('BonA', 'button_b_black', (51, 51), 1.0, A_BOX),
    ('AonB', 'button_a_black', (51, 51), 1.0, ABXY_BOX),
    ('HudDpad', 'dpad_black:no-marks:centred', (41, 41), 1.0, (0, 0, 41, 40)),
    ('HudDpadDot', 'dot', (7, 13), 1.0, None),
]

# The game's sprites in Default.dds: x, y, w, h, the cell (the skins / HUD widgets' names).
SLOTS = [
    (810, 1, 51, 51, 'A'), (864, 1, 51, 51, 'Y'), (918, 1, 51, 51, 'X'), (972, 1, 51, 51, 'B'),
    (472, 85, 51, 51, 'A'), (526, 85, 51, 51, 'Y'), (580, 85, 51, 51, 'X'), (634, 85, 51, 51, 'B'),
    (471, 0, 40, 41, 'Stick'), (512, 0, 40, 41, 'Dpad'), (553, 0, 40, 41, 'Plus'),
    (471, 42, 40, 41, 'Minus'),
    (779, 54, 40, 41, 'StickL'), (819, 54, 41, 41, 'HudDpad'), (861, 54, 40, 41, 'Plus'), (902, 54, 40, 41, 'Minus'),
    (943, 54, 40, 41, 'L'),
    (687, 96, 40, 41, 'LGrey'), (728, 96, 40, 41, 'RGrey'), (769, 96, 40, 41, 'R'),
    (786, 150, 40, 41, 'StickR'),
    # 2026-12-16 (the user: a Back still in the hints, Polish "Naciśnij [Back], by wyświetlić mapę"): the HUD widget
    # ControlBack (HudWidgets Mapping 786 191 836 234; its drawn part 790..829 x 195..229), in no skin.
    (790, 192, 40, 41, 'Minus'),
    (970, 96, 7, 13, 'HudDpadDot'),
    (725, 930, 41, 42, 'ZL'), (766, 930, 41, 42, 'ZR'),
]


def without_marks(src):
    """The icon with its marks inside it (white shapes the outline does not reach) painted black: of the light
    pixels' 4-connected shapes (grey level 32 and up, the marks' soft edges with them) the largest is the outline."""
    w, h = src.size
    px = src.load()
    light = [[px[x, y][3] > 0 and sum(px[x, y][:3]) >= 96 for x in range(w)] for y in range(h)]
    seen = [[False] * w for _ in range(h)]
    shapes = []
    for y0 in range(h):
        for x0 in range(w):
            if not light[y0][x0] or seen[y0][x0]:
                continue
            shape, todo = [], [(x0, y0)]
            seen[y0][x0] = True
            while todo:
                x, y = todo.pop()
                shape.append((x, y))
                for xx, yy in ((x + 1, y), (x - 1, y), (x, y + 1), (x, y - 1)):
                    if 0 <= xx < w and 0 <= yy < h and light[yy][xx] and not seen[yy][xx]:
                        seen[yy][xx] = True
                        todo.append((xx, yy))
            shapes.append(shape)
    shapes.sort(key=len)
    for shape in shapes[:-1]:
        for x, y in shape:
            px[x, y] = (0, 0, 0, px[x, y][3])
    return src


def dot_image(size):
    """The hints' white dot, its middle DOT_FAR above its pivot (coverage of 16 x 16 points a texel)."""
    cell = Image.new('RGBA', size, (255, 255, 255, 0))
    p = cell.load()
    cx, cy = DOT_PIVOT[0], DOT_PIVOT[1] - DOT_FAR
    for y in range(size[1]):
        for x in range(size[0]):
            n = sum((x + (i + 0.5) / 16 - cx) ** 2 + (y + (j + 0.5) / 16 - cy) ** 2 <= DOT_RADIUS ** 2
                    for i in range(16) for j in range(16))
            p[x, y] = (255, 255, 255, round(n * 255 / 256))
    return cell


def cell_image(icon, size, alpha, box=None):
    if icon == 'dot':
        return dot_image(size)
    icon, *how = icon.split(':')
    src = Image.open(os.path.join(ICONS, icon + '.png')).convert('RGBA')
    if 'no-marks' in how:
        src = without_marks(src)
    src = src.crop(src.getchannel('A').getbbox())
    w, h = size
    bx, by, bw, bh = box if box else (0, 0, w, h)
    scale = min(bw / src.width, bh / src.height)
    dw, dh = max(1, round(src.width * scale)), max(1, round(src.height * scale))
    # Scaled premultiplied (no dark fringes from the transparent pixels' colour), then back to straight alpha.
    pm = Image.new('RGBA', src.size)
    px, out = src.load(), pm.load()
    for y in range(src.height):
        for x in range(src.width):
            r, g, b, a = px[x, y]
            out[x, y] = (r * a // 255, g * a // 255, b * a // 255, a)
    cell = Image.new('RGBA', size, (0, 0, 0, 0))
    if 'centred' in how:  # in the box's exact middle, half texels too: placed at 8 times the size, then made smaller
        big = Image.new('RGBA', (w * 8, h * 8), (0, 0, 0, 0))
        big.paste(pm.resize((dw * 8, dh * 8), Image.LANCZOS), (bx * 8 + (bw - dw) * 4, by * 8 + (bh - dh) * 4))
        cell = big.resize(size, Image.BOX)
    else:
        pm = pm.resize((dw, dh), Image.LANCZOS)
        cell.paste(pm, (bx + (bw - dw) // 2, by + (bh - dh) // 2))
    p = cell.load()
    for y in range(h):
        for x in range(w):
            r, g, b, a = p[x, y]
            if a:
                r, g, b = (min(255, c * 255 // a) for c in (r, g, b))
            p[x, y] = (r, g, b, round(a * alpha))
    # The transparent pixels: the colour of the drawn ones next to them (a few rings outward).
    known = [[p[x, y][3] > 0 for x in range(w)] for y in range(h)]
    for _ in range(4):
        grown = []
        for y in range(h):
            for x in range(w):
                if known[y][x]:
                    continue
                acc, n = [0, 0, 0], 0
                for dy in (-1, 0, 1):
                    for dx in (-1, 0, 1):
                        xx, yy = x + dx, y + dy
                        if 0 <= xx < w and 0 <= yy < h and known[yy][xx]:
                            c = p[xx, yy]
                            acc = [acc[k] + c[k] for k in range(3)]
                            n += 1
                if n:
                    grown.append((x, y, tuple(v // n for v in acc)))
        for x, y, c in grown:
            p[x, y] = c + (0,)
            known[y][x] = True
    return cell


def build():
    cells, places, x = [], {}, 0
    for name, icon, size, alpha, box in CELLS:
        img = cell_image(icon, size, alpha, box)
        places[name] = (len(cells), x, 0, size[0], size[1])
        cells.append((x, img))
        x += size[0]
    sheet = Image.new('RGBA', (x, max(c[1].height for c in cells)), (0, 0, 0, 0))
    for cx, img in cells:
        sheet.paste(img, (cx, 0))
    return sheet, places


def main():
    if len(sys.argv) == 4 and sys.argv[1] == '--preview':
        sheet, places = build()
        atlas = Image.open(sys.argv[2]).convert('RGBA')
        for x, y, w, h, name in SLOTS:
            _, sx, sy, cw, ch = places[name]
            atlas.paste(sheet.crop((sx, sy, sx + cw, sy + ch)), (x, y))
        atlas.save(sys.argv[3])
        return
    if len(sys.argv) != 2:
        print(__doc__)
        sys.exit(1)
    sheet, places = build()
    buf = io.BytesIO()
    sheet.save(buf, 'PNG', optimize=True)
    png = buf.getvalue()
    png_path = os.path.splitext(sys.argv[1])[0] + '.png'
    with open(png_path, 'wb') as f:
        f.write(png)
    lines = ['// mf2_nx: written by tools/switch_buttons.py (do not edit). The Switch buttons drawn over the game\'s',
             '// GUI atlas (Default.dds, 1024x1024 DXT5): a PNG of the icons at their sizes (no pixel of the game\'s),',
             '// the cells\' places in it (x, y, w, h) and the slots in the atlas (x, y, w, h, cell). Icons: Kenney\'s',
             '// "Nintendo Switch" input prompts (CC0), made black with a white outline.', '',
             'constexpr uint32_t kCellSheetW = %d, kCellSheetH = %d;' % sheet.size,
             'constexpr uint8_t kCellSheetPng[] = {', '#embed "%s"' % os.path.basename(png_path), '};']
    lines.append('')
    lines.append('enum ButtonCell : uint16_t {')
    lines.append('  ' + ', '.join('kCell%s' % name for name, *_ in CELLS) + ', kCellCount')
    lines.append('};')
    lines.append('constexpr uint16_t kCellPlaces[kCellCount][4] = {')
    for name, *_ in CELLS:
        _, sx, sy, cw, ch = places[name]
        lines.append('    {%d, %d, %d, %d},  // %s' % (sx, sy, cw, ch, name))
    lines.append('};')
    lines.append('constexpr uint16_t kButtonSlots[%d][5] = {' % len(SLOTS))
    for x, y, w, h, name in SLOTS:
        lines.append('    {%d, %d, %d, %d, kCell%s},' % (x, y, w, h, name))
    lines.append('};')
    with open(sys.argv[1], 'w', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')
    print('%s: %d cells, %d slots, PNG %d bytes (%dx%d)' % (sys.argv[1], len(CELLS), len(SLOTS), len(png),
                                                           sheet.width, sheet.height))


if __name__ == '__main__':
    main()
