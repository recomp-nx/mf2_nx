#!/usr/bin/env python3
"""mf2_nx (2026-12-14): the Controls screen's controller as a Switch Pro Controller (app/src/cpu/mf2_switch_controller.cpp).

    python3 tools/switch_controller.py <output: app/src/cpu/mf2_switch_controller.inc> [--preview <Controls screenshot>
        <output PNG>]

The picture is the user's (tools/switch_controller/pro_controller.png, 1024x1024 RGBA, the background already
transparent). The game's Controls screen (/config/gui/ScreenLayouts/ControlsGamepad in gui-main.sds) draws
/maps/gui/Controller.dds (512x512 DXT5) over the image widget "Controler", and its label lines are dock panels
(gb_line*: a line groupbox with a skin controllerLines{Up,Down}{Left,Right} and an empty spacer, gb_empty*): an L
whose horizontal runs under the label and whose vertical ends at the button with a dot. On the left the panel starts
at the label's x 0.1391 (the line first, then the spacer); on the right it ends at x 0.8584 (xOrigin 1: the spacer
first). An Up line's horizontal is the panel's top edge and its button the bottom-right / bottom-left corner; a Down
line's horizontal is the bottom edge and its button the top corner. Values are fractions of the screen (the layout's
1600x900 reference, drawn at 1280x720), each a 6-character string ("0.3521"), so they are changed in place.

Writes the C++ include: the 512x512 picture as a PNG (the user's picture scaled by 0.5, its rows 244-780 at rows
122-390), and the layout's changes: for each widget its old and new position x, y and size x, y (the runtime changes a
widget only where all four old values are found). The face buttons by letter (the SDK's default mapping: the Switch's A
is the game's A), so their labels change places to keep the lines apart: X takes the top slot (the 360's Y), then A
(the 360's B), B (the 360's A), Y (the 360's X).
"""
import io
import os
import sys

from PIL import Image, ImageDraw

HERE = os.path.dirname(os.path.abspath(__file__))
SOURCE = os.path.join(HERE, 'switch_controller', 'pro_controller.png')

SCREEN_W, SCREEN_H = 1280, 720
TEX = 512
SRC_TOP, SRC_BOTTOM = 244, 780          # the picture's rows with the controller
TEX_TOP = (TEX - (SRC_BOTTOM - SRC_TOP) // 2) // 2   # 122: centred in the texture
# The image widget (xOrigin 0.5, yOrigin 0): wider than the 360's (0.2419 x 0.4174), square on screen so the texture's
# texels are square; its top so that the shoulder buttons sit below the top labels' lines and the X button above
# the first face label's line.
CTRL_W = 0.2900
CTRL_H = round(CTRL_W * SCREEN_W / SCREEN_H, 4)
CTRL_Y = 0.2361
PX = CTRL_W * SCREEN_W / TEX            # screen pixels a texel
LEFT_PX = SCREEN_W / 2 - CTRL_W * SCREEN_W / 2
TOP_PX = CTRL_Y * SCREEN_H


def screen(x, y):
    """A point of the user's picture on the 1280x720 screen."""
    u, v = x * TEX / 1024, TEX_TOP + (y - SRC_TOP) * TEX / 1024
    return LEFT_PX + u * PX, TOP_PX + v * PX


def f4(v):
    s = '%.4f' % v
    assert len(s) == 6 and 0 <= v < 1, v
    return s


# Each line: its panel, spacer and line widgets, the side, Up or Down, the label's line (the panel's original top for
# Up, bottom for Down; for the face buttons the slot it moves to) and the button's point in the user's picture.
LEFT_X, LEFT_W = 0.1391, 0.3612
RIGHT_X, RIGHT_W = 0.8584, 0.3582
LINES = [
    # panel, spacer, line, side, kind, label line, old (y, h, line width), button (picture x, y)
    ('gb_lineLT', 'gb_empty', 'lineLT', 'L', 'Up', 0.3521, (0.3521, 0.0290, 0.3010), (240, 285)),        # ZL
    ('gb_lineLB', 'gb_empty01', 'lineLB', 'L', 'Up', 0.3983, (0.3983, 0.0331, 0.2861), (215, 345)),      # L
    ('gb_lineBack', 'gb_empty02', 'lineBack', 'L', 'Up', 0.4428, (0.4428, 0.0748, 0.3383), (389, 494)),  # -
    ('gb_lineLThumb', 'gb_empty03', 'lineLThumb', 'L', 'Up', 0.4937, (0.4937, 0.0197, 0.2928), (236, 570)),  # L stick
    # D-pad right (Next Radio Station, the Driving tab only): its label moved up (LABELS) so its line passes above the
    # D-pad (its top at 393 px) and drops onto the right arm, not through the D-pad.
    ('gb_lineDPADR', 'gb_empty04', 'lineDPADR', 'L', 'Up', 0.5405, (0.5670, 0.0200, 0.3403), (412, 664)),
    ('gb_lineDPADL', 'gb_empty05', 'lineDPADL', 'L', 'Down', 0.6813, (0.5793, 0.1020, 0.3142), (312, 664)),  # D-pad left
    ('gb_lineDPAD', 'gb_empty06', 'lineDPAD', 'L', 'Down', 0.7472, (0.5802, 0.1670, 0.3266), (363, 655)),    # D-pad
    ('gb_lineRT', 'gb_empty07', 'lineRT', 'R', 'Up', 0.3521, (0.3521, 0.0290, 0.2980), (780, 285)),      # ZR
    ('gb_lineRB', 'gb_empty08', 'lineRB', 'R', 'Up', 0.3983, (0.3983, 0.0331, 0.2849), (805, 345)),      # R
    ('gb_lineStart', 'gb_empty09', 'lineStart', 'R', 'Up', 0.4427, (0.4427, 0.0760, 0.3354), (633, 494)),  # +
    ('gb_lineX', 'gb_empty13', 'lineX', 'R', 'Down', 0.4923, (0.5066, 0.1522, 0.3089), (800, 487)),     # X: the top slot
    ('gb_lineA', 'gb_empty12', 'lineA', 'R', 'Down', 0.5563, (0.5400, 0.0678, 0.2903), (858, 575)),     # A: the 2nd
    ('gb_lineB', 'gb_empty11', 'lineB', 'R', 'Down', 0.6078, (0.5066, 0.0497, 0.2721), (790, 630)),     # B: the 3rd
    ('gb_lineY', 'gb_empty10', 'lineY', 'R', 'Down', 0.6588, (0.4752, 0.0171, 0.2903), (693, 585)),     # Y: the 4th
    ('gb_lineRThumb', 'gb_empty14', 'lineRThumb', 'R', 'Down', 0.7195, (0.5825, 0.1370, 0.3270), (636, 660)),  # R stick
]
# Labels moved: (widget, x, old y, new y); size 0.2451 x 0.0375 as it is. The face buttons' change places; txtDPADR
# (the Driving tab's Next Radio Station; the Walking tab's Stealth Move above it is empty there) 0.0265 up, its line
# 0.0336 below its top as before.
LABELS = [('txtX', 0.8584, 0.6216, 0.4544), ('txtA', 0.8584, 0.5708, 0.5187), ('txtB', 0.8584, 0.5187, 0.5708),
          ('txtY', 0.8584, 0.4544, 0.6216), ('txtDPADR', 0.1391, 0.5334, 0.5069)]


def patches():
    """(widget, old (pos x, pos y, size x, size y), new (...)) as 6-character strings."""
    out = [('Controler', ('0.5000', '0.3326', '0.2419', '0.4174'),
            ('0.5000', f4(CTRL_Y), f4(CTRL_W), f4(CTRL_H)))]
    geometry = []
    for panel, spacer, line, side, kind, label, (oy, oh, ow), (bx, by) in LINES:
        sx, sy = screen(bx, by)
        bxf, byf = sx / SCREEN_W, sy / SCREEN_H
        if kind == 'Up':
            y, h = label, byf - label
        else:
            y, h = byf, label - byf
        assert h > 0.004, (panel, kind, label, byf)
        if side == 'L':
            w = bxf - LEFT_X
            assert 0.02 < w < LEFT_W - 0.005, (panel, w)
            w, h, y = round(w, 4), round(h, 4), round(y, 4)
            out.append((panel, (f4(LEFT_X), f4(oy), f4(LEFT_W), f4(oh)), (f4(LEFT_X), f4(y), f4(LEFT_W), f4(h))))
            out.append((line, ('0.0000', '0.0000', f4(ow), f4(oh)), ('0.0000', '0.0000', f4(w), f4(h))))
            out.append((spacer, (f4(ow), '0.0000', f4(LEFT_W - ow), f4(oh)),
                        (f4(w), '0.0000', f4(LEFT_W - w), f4(h))))
            x0 = LEFT_X
        else:
            w = RIGHT_X - bxf
            assert 0.02 < w < RIGHT_W - 0.005, (panel, w)
            w, h, y = round(w, 4), round(h, 4), round(y, 4)
            out.append((panel, (f4(RIGHT_X), f4(oy), f4(RIGHT_W), f4(oh)), (f4(RIGHT_X), f4(y), f4(RIGHT_W), f4(h))))
            out.append((spacer, ('0.0000', '0.0000', f4(RIGHT_W - ow), f4(oh)),
                        ('0.0000', '0.0000', f4(RIGHT_W - w), f4(h))))
            out.append((line, (f4(RIGHT_W - ow), '0.0000', f4(ow), f4(oh)),
                        (f4(RIGHT_W - w), '0.0000', f4(w), f4(h))))
            x0 = RIGHT_X
        geometry.append((side, kind, x0, y, w, h))
    for name, x, oy, ny in LABELS:
        out.append((name, (f4(x), f4(oy), '0.2451', '0.0375'), (f4(x), f4(ny), '0.2451', '0.0375')))
    return out, geometry


def texture():
    src = Image.open(SOURCE).convert('RGBA')
    assert src.size == (1024, 1024), src.size
    crop = src.crop((0, SRC_TOP, 1024, SRC_BOTTOM))
    # Scaled with premultiplied alpha (no dark fringe from the transparent pixels' colour), then un-premultiplied.
    pm = Image.alpha_composite(Image.new('RGBA', crop.size, (0, 0, 0, 0)), crop)
    r, g, b, a = pm.split()
    import numpy as np
    arr = np.asarray(pm).astype(np.float32)
    arr[..., :3] *= arr[..., 3:4] / 255.0
    pre = Image.fromarray(arr.clip(0, 255).astype(np.uint8), 'RGBA')
    small = pre.resize((TEX, (SRC_BOTTOM - SRC_TOP) // 2), Image.LANCZOS)
    s = np.asarray(small).astype(np.float32)
    alpha = s[..., 3:4]
    rgb = np.where(alpha > 0, s[..., :3] * 255.0 / np.maximum(alpha, 1), 0)
    # The fully transparent texels take the colour of the controller (its mean), so bilinear filtering at the edge
    # does not darken or lighten it.
    mean = (s[..., :3].sum((0, 1)) * 255.0 / max(alpha.sum(), 1)).reshape(1, 1, 3)
    rgb = np.where(alpha > 0, rgb, mean)
    out = np.concatenate([rgb, alpha], 2).clip(0, 255).astype(np.uint8)
    tex = Image.new('RGBA', (TEX, TEX), tuple(int(c) for c in mean.reshape(3)) + (0,))
    tex.paste(Image.fromarray(out, 'RGBA'), (0, TEX_TOP))
    return tex


def preview(shot_path, out_path, tex, geometry):
    """The screenshot's panel area covered, the new picture, lines and labels drawn (an approximation)."""
    shot = Image.open(shot_path).convert('RGBA')
    old = shot.copy()
    d = ImageDraw.Draw(shot)
    d.rectangle((170, 226, 1110, 555), fill=(28, 28, 32, 255))
    big = tex.resize((round(TEX * PX), round(TEX * PX)), Image.LANCZOS)
    shot.alpha_composite(big, (round(LEFT_PX), round(TOP_PX)))
    # Labels: the old screenshot's text boxes moved (left x 178-492, right x 785-1099, 27 px high above the line).
    left_labels = [0.3186, 0.3649, 0.4092, 0.4598, 0.4932, 0.7086]
    for ty in left_labels:
        y = round(ty * SCREEN_H)
        shot.alpha_composite(old.crop((178, y, 500, y + 25)), (178, y))
    right_old = {'RT': 0.3186, 'RB': 0.3649, 'Start': 0.4088, 'Y': 0.4544, 'B': 0.5187, 'A': 0.5708, 'X': 0.6216,
                 'RThumb': 0.6818, 'RThumb02': 0.7161}
    right_new = dict(right_old, X=0.4544, A=0.5187, B=0.5708, Y=0.6216)
    for k, oy in right_old.items():
        y0, y1 = round(oy * SCREEN_H), round(right_new[k] * SCREEN_H)
        shot.alpha_composite(old.crop((780, y0, 1100, y0 + 25)), (780, y1))
    d = ImageDraw.Draw(shot)
    for side, kind, x0, y, w, h in geometry:
        if side == 'L':
            xa, xb = x0 * SCREEN_W, (x0 + w) * SCREEN_W   # label end, button end
        else:
            xa, xb = x0 * SCREEN_W, (x0 - w) * SCREEN_W
        yt, yb = y * SCREEN_H, (y + h) * SCREEN_H
        ylab, ybtn = (yt, yb) if kind == 'Up' else (yb, yt)
        d.line((xa, ylab, xb, ylab), fill=(255, 255, 255, 255), width=2)
        d.line((xb, ylab, xb, ybtn), fill=(255, 255, 255, 255), width=2)
        d.ellipse((xb - 3, ybtn - 3, xb + 3, ybtn + 3), fill=(255, 255, 255, 255), outline=(0, 0, 0, 255))
    shot.convert('RGB').save(out_path)


def main():
    args = sys.argv[1:]
    if not args:
        sys.exit(__doc__)
    tex = texture()
    pts, geometry = patches()
    buf = io.BytesIO()
    tex.save(buf, 'PNG', optimize=True)
    png = buf.getvalue()
    png_path = os.path.splitext(args[0])[0] + '.png'  # the include's #embed
    with open(png_path, 'wb') as f:
        f.write(png)
    lines = ['// mf2_nx (2026-12-14): made by tools/switch_controller.py from tools/switch_controller/pro_controller.png',
             '// (the user\'s picture of a Switch Pro Controller). Do not edit.',
             'constexpr uint32_t kControllerTexSize = %d;' % TEX,
             'constexpr uint8_t kControllerPng[] = {', '#embed "%s"' % os.path.basename(png_path), '};']
    lines.append('// The ControlsGamepad layout: widget, old position x, y and size x, y, then the new ones.')
    lines.append('struct LayoutChange {')
    lines.append('  const char *widget;')
    lines.append('  const char *old_values[4];')
    lines.append('  const char *new_values[4];')
    lines.append('};')
    lines.append('constexpr LayoutChange kLayoutChanges[] = {')
    for name, old, new in pts:
        lines.append('    {"%s", {%s}, {%s}},' % (name, ', '.join('"%s"' % v for v in old),
                                                 ', '.join('"%s"' % v for v in new)))
    lines.append('};')
    with open(args[0], 'w', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')
    print('%s: the picture %d bytes (PNG), %d layout changes' % (args[0], len(png), len(pts)))
    for name, old, new in pts:
        print('  %-14s %s -> %s' % (name, ' '.join(old), ' '.join(new)))
    if '--preview' in args:
        i = args.index('--preview')
        preview(args[i + 1], args[i + 2], tex, geometry)
        print('preview:', args[i + 2])


if __name__ == '__main__':
    main()
