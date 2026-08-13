#!/usr/bin/env python3
"""Convert the artwork in temp/ and guide/ into the packed binary blobs and
generated headers that src/main.c expects.

Everything the Mac has to touch at runtime is baked here so the 68000 never
does anything more expensive than a shift, an add and a table lookup.

Outputs
    src/sprites/boston_bg.bin     512x342 1bpp, rowBytes 64  (map, no trees)
    src/sprites/boston_tmask.bin  512x342 1bpp, tree occluder silhouette
    src/sprites/boston_tart.bin   512x342 1bpp, tree line art
    src/sprites/path.bin          int16 (x,y) pairs, 1px spacing
    src/sprites/sprites.bin       all small sprites, 1 uint32 per row, left aligned
    src/sprites/ui.bin            opaque HUD panels, natural rowBytes
    src/generated.h               offsets, sizes, level tables
"""

import os
import math
import numpy as np
from PIL import Image, ImageFilter
from collections import deque

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TEMP = os.path.join(ROOT, "temp")
GUIDE = os.path.join(ROOT, "guide")
OUT = os.path.join(ROOT, "src", "sprites")

SCREEN_W, SCREEN_H = 512, 342
ROW_BYTES = SCREEN_W // 8

# ---------------------------------------------------------------- helpers


def load_bw(path):
    """True where the pixel is black (1 == black, matching Mac 1bpp)."""
    return np.array(Image.open(path).convert("L")) < 128


def dilate(mask, k):
    if k <= 0:
        return mask
    f = Image.fromarray((mask * 255).astype("uint8")).filter(ImageFilter.MaxFilter(2 * k + 1))
    return np.array(f) > 127


def erode(mask, k):
    if k <= 0:
        return mask
    f = Image.fromarray((mask * 255).astype("uint8")).filter(ImageFilter.MinFilter(2 * k + 1))
    return np.array(f) > 127


def silhouette(art):
    """Filled outline -> solid mask, used both as the transparency mask and as
    the solid 'just been hit' pose. Some of the artwork has small breaks in its
    outline that would let the fill escape, so close them first."""
    closed = erode(dilate(art, 1), 1)   # morphological close: seals 1-2px gaps
    return _fill(closed) | art


def _fill(art):
    """Flood fills from the border; anything the fill cannot reach is interior."""
    h, w = art.shape
    outside = np.zeros_like(art)
    q = deque()
    for x in range(w):
        for y in (0, h - 1):
            if not art[y, x] and not outside[y, x]:
                outside[y, x] = True
                q.append((y, x))
    for y in range(h):
        for x in (0, w - 1):
            if not art[y, x] and not outside[y, x]:
                outside[y, x] = True
                q.append((y, x))
    while q:
        cy, cx = q.popleft()
        for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            ny, nx = cy + dy, cx + dx
            if 0 <= ny < h and 0 <= nx < w and not art[ny, nx] and not outside[ny, nx]:
                outside[ny, nx] = True
                q.append((ny, nx))
    return ~outside


def pack_rows(mask, row_bytes):
    """Pack a boolean array MSB first into row_bytes bytes per row."""
    h, w = mask.shape
    pad = row_bytes * 8 - w
    if pad < 0:
        raise ValueError("row_bytes too small")
    m = np.pad(mask, ((0, 0), (0, pad)), constant_values=False)
    return np.packbits(m, axis=1).tobytes()


def pack_longs(mask):
    """One big-endian uint32 per row, leftmost pixel in bit 31. Sprites are
    capped at 24px so a byte-granular shift of 0..15 still fits in two longs."""
    h, w = mask.shape
    if w > 24:
        raise ValueError("sprite too wide for the long-per-row format: %d" % w)
    out = bytearray()
    for y in range(h):
        v = 0
        for x in range(w):
            if mask[y, x]:
                v |= 1 << (31 - x)
        out += v.to_bytes(4, "big")
    return bytes(out)


# ---------------------------------------------------------------- map layers


def build_map():
    bg = load_bw(os.path.join(TEMP, "BostonBackground.png"))
    fg = np.array(Image.open(os.path.join(TEMP, "BostonForeground.png")).convert("RGBA"))
    tmask = fg[:, :, 3] >= 128
    tart = tmask & (fg[:, :, 0] < 128)

    return bg, tmask, tart


# ---------------------------------------------------------------- path


def trace_path():
    rgb = np.array(Image.open(os.path.join(GUIDE, "guide.png")).convert("RGB")).astype(int)
    red = np.abs(rgb - [237, 28, 36]).sum(axis=2) < 200
    pts = set(zip(*np.where(red)))
    cur = max(pts, key=lambda p: p[1])  # church doorway, right hand end
    order = [cur]
    unvisited = set(pts)
    unvisited.discard(cur)
    while True:
        nxt = None
        for r in range(1, 6):
            near = [p for p in unvisited if max(abs(p[0] - cur[0]), abs(p[1] - cur[1])) <= r]
            if near:
                nxt = min(near, key=lambda p: (p[0] - cur[0]) ** 2 + (p[1] - cur[1]) ** 2)
                break
        if nxt is None:
            break
        for p in [p for p in unvisited if max(abs(p[0] - cur[0]), abs(p[1] - cur[1])) <= 2]:
            unvisited.discard(p)
        unvisited.discard(nxt)
        cur = nxt
        order.append(cur)
    return [(float(p[1]), float(p[0])) for p in order]


def smooth(pts, window=7):
    n = len(pts)
    out = []
    half = window // 2
    for i in range(n):
        a = max(0, i - half)
        b = min(n, i + half + 1)
        out.append((sum(p[0] for p in pts[a:b]) / (b - a), sum(p[1] for p in pts[a:b]) / (b - a)))
    # keep the real endpoints, smoothing pulls them inward
    out[0], out[-1] = pts[0], pts[-1]
    return out


def resample(pts, step=1.0):
    out = [pts[0]]
    carry = 0.0
    for i in range(len(pts) - 1):
        x0, y0 = pts[i]
        x1, y1 = pts[i + 1]
        seg = math.hypot(x1 - x0, y1 - y0)
        if seg < 1e-6:
            continue
        t = step - carry
        while t <= seg:
            out.append((x0 + (x1 - x0) * t / seg, y0 + (y1 - y0) * t / seg))
            t += step
        carry = seg - (t - step)
    return out


def build_path():
    raw = trace_path()
    pts = resample(smooth(raw), 1.0)
    # Snakes walk off the bottom edge; the sprite is clipped there so we keep
    # every point and let the level despawn them once the table runs out.
    data = bytearray()
    for x, y in pts:
        ix = int(round(x))
        iy = int(round(y))
        data += int(ix).to_bytes(2, "big", signed=True)
        data += int(iy).to_bytes(2, "big", signed=True)
    return pts, bytes(data)


# ---------------------------------------------------------------- sprites

# Erase box for one heart inside Hearts.png, found from the artwork: the three
# heart glyphs sit at x = 4/23/42, rows 7..23.
HEART_X0, HEART_ADV, HEART_W = 3, 19, 15
HEART_Y0, HEART_H = 6, 19


sprite_blob = bytearray()
sprite_defs = []  # (name, art_long_off, mask_long_off, w, h)


def add_sprite(name, art, mask=None):
    global sprite_blob
    h, w = art.shape
    art_off = len(sprite_blob) // 4
    sprite_blob += pack_longs(art)
    if mask is None:
        mask_off = 0xFFFF
    else:
        mask_off = len(sprite_blob) // 4
        sprite_blob += pack_longs(mask)
    sprite_defs.append((name, art_off, mask_off, w, h))
    return art_off


ui_blob = bytearray()
ui_defs = []  # (name, byte_off, row_bytes, w, h)


def add_ui(name, art):
    global ui_blob
    h, w = art.shape
    rb = (w + 7) // 8
    off = len(ui_blob)
    ui_blob += pack_rows(art, rb)
    ui_defs.append((name, off, rb, w, h))


def crosshair():
    """Aiming reticle drawn in place of the system arrow over the play field.
    It is XORed onto the screen, so two pixel thick arms keep it readable over
    both the white streets and the black line work."""
    w = h = 13
    art = np.zeros((h, w), bool)
    c = 6
    for d in (3, 4, 5, 6):
        art[c - d, c] = art[c - d, c + 1] = True
        art[c + d, c] = art[c + d, c + 1] = True
        art[c, c - d] = art[c + 1, c - d] = True
        art[c, c + d] = art[c + 1, c + d] = True
    return art


def build_sprites():
    # Snakes: two wiggle frames, plus a solid version of each. Drawing the
    # silhouette for a couple of frames is how a hit reads on a 1-bit screen.
    for i in (1, 2):
        a = load_bw(os.path.join(TEMP, "Snake%d.png" % i))
        sil = silhouette(a)
        add_sprite("SNAKE%d" % i, a, sil)
        add_sprite("SNAKEHIT%d" % i, sil, sil)

    # Guns: art gives us East and North; West and South are free by mirroring.
    # Frame 0 is at rest, frame 1 has the barrel out (fired).
    east = [load_bw(os.path.join(TEMP, "Gun1.png")), load_bw(os.path.join(TEMP, "Gun2.png"))]
    north = [load_bw(os.path.join(TEMP, "Gun1Up.png")), load_bw(os.path.join(TEMP, "Gun2Up.png"))]
    dirs = {
        "E": east,
        "N": north,
        "W": [np.fliplr(a) for a in east],
        "S": [np.flipud(a) for a in north],
    }
    for d in ("E", "N", "W", "S"):
        for f in (0, 1):
            a = np.ascontiguousarray(dirs[d][f])
            add_sprite("GUN_%s%d" % (d, f), a, silhouette(a))

    spot = load_bw(os.path.join(TEMP, "TroopSpot.png"))
    add_sprite("SPOT", spot)

    qm = load_bw(os.path.join(TEMP, "QuestionMark.png"))
    add_sprite("QMARK", qm, silhouette(qm))

    # Numbers.png runs 1..9 then 0, twenty rows each. Digits get a solid
    # rectangular mask so redrawing a counter clears the old glyph in the same
    # pass - the cells butt up against each other exactly.
    nums = load_bw(os.path.join(TEMP, "Numbers.png"))
    for d in range(10):
        band = 9 if d == 0 else d - 1
        glyph = np.ascontiguousarray(nums[band * 20:(band + 1) * 20])
        add_sprite("DIGIT%d" % d, glyph, np.ones_like(glyph))

    # Blank art over a solid mask: paints a lost heart out of the panel.
    add_sprite("HEARTOFF", np.zeros((HEART_H, HEART_W), bool), np.ones((HEART_H, HEART_W), bool))

    add_sprite("CROSS", crosshair())

    bullet = np.ones((1, 2), bool)
    add_sprite("BULLET", bullet, bullet)

    for name, fn in (("HEARTS", "Hearts.png"), ("MONEY", "MoneyCounter.png"), ("CARD", "ShopCard.png")):
        add_ui(name, load_bw(os.path.join(TEMP, fn)))


# ---------------------------------------------------------------- level data

# Green markers from guide.png. Four of them sit far off the path (no part of
# the route is within a turret's reach) so they are dropped and that corner of
# the map is used for the shop instead.
ALL_SPOTS = [
    (341, 28), (237, 143), (253, 185), (285, 189), (472, 218), (188, 242),
    (162, 252), (411, 259), (185, 262), (129, 263), (149, 271), (172, 279),
    (386, 279), (117, 285), (144, 298), (91, 300), (116, 320), (329, 327),
]
DEAD_SPOTS = {(472, 218), (411, 259), (386, 279), (329, 327)}
SPOTS = [s for s in ALL_SPOTS if s not in DEAD_SPOTS]


def write_header(path_pts):
    lines = []
    w = lines.append
    w("/* Generated by tools/mkassets.py - do not edit. */")
    w("#ifndef GENERATED_H")
    w("#define GENERATED_H")
    w("")
    w("#define kPathLen %d" % len(path_pts))
    w("")
    w("/* Indices into gSprites (see SpriteDef gSpriteDefs[]). */")
    w("enum {")
    for i, (name, _, _, _, _) in enumerate(sprite_defs):
        w("    kSpr%s = %d," % (name.title().replace("_", ""), i))
    w("    kSprCount = %d" % len(sprite_defs))
    w("};")
    w("")
    w("typedef struct {")
    w("    unsigned short artOff;   /* long offset into gSprites */")
    w("    unsigned short maskOff;  /* 0xFFFF when the sprite is opaque art only */")
    w("    unsigned char  w, h;")
    w("} SpriteDef;")
    w("")
    w("static const SpriteDef gSpriteDefs[kSprCount] = {")
    for name, ao, mo, sw, sh in sprite_defs:
        w("    { %5d, 0x%04X, %2d, %2d },  /* %s */" % (ao, mo, sw, sh, name))
    w("};")
    w("")
    w("/* Opaque HUD panels, stored at their own rowBytes. */")
    w("enum {")
    for i, (name, _, _, _, _) in enumerate(ui_defs):
        w("    kUi%s = %d," % (name.title(), i))
    w("    kUiCount = %d" % len(ui_defs))
    w("};")
    w("")
    w("typedef struct {")
    w("    unsigned short off;      /* byte offset into gUiData */")
    w("    unsigned char  rowBytes, w, h;")
    w("} UiDef;")
    w("")
    w("static const UiDef gUiDefs[kUiCount] = {")
    for name, off, rb, uw, uh in ui_defs:
        w("    { %5d, %2d, %2d, %2d },  /* %s */" % (off, rb, uw, uh, name))
    w("};")
    w("")
    w("/* Buildable positions, centre points, taken from the green markers. */")
    w("#define kNumSpots %d" % len(SPOTS))
    w("static const short gSpotX[kNumSpots] = { %s };" % ", ".join(str(x) for x, _ in SPOTS))
    w("static const short gSpotY[kNumSpots] = { %s };" % ", ".join(str(y) for _, y in SPOTS))
    w("")
    w("/* Erase box for heart n inside the hearts panel. */")
    w("#define kHeartX0  %d" % HEART_X0)
    w("#define kHeartAdv %d" % HEART_ADV)
    w("#define kHeartY0  %d" % HEART_Y0)
    w("")
    w("#endif /* GENERATED_H */")
    with open(os.path.join(ROOT, "src", "generated.h"), "w") as f:
        f.write("\n".join(lines) + "\n")


# ---------------------------------------------------------------- main


def main():
    os.makedirs(OUT, exist_ok=True)

    bg, tmask, tart = build_map()
    for name, layer in (("boston_bg", bg), ("boston_tmask", tmask), ("boston_tart", tart)):
        data = pack_rows(layer, ROW_BYTES)
        assert len(data) == ROW_BYTES * SCREEN_H
        open(os.path.join(OUT, name + ".bin"), "wb").write(data)

    pts, path_data = build_path()
    open(os.path.join(OUT, "path.bin"), "wb").write(path_data)

    build_sprites()
    open(os.path.join(OUT, "sprites.bin"), "wb").write(bytes(sprite_blob))
    open(os.path.join(OUT, "ui.bin"), "wb").write(bytes(ui_blob))

    write_header(pts)

    print("map layers   3 x %d bytes" % (ROW_BYTES * SCREEN_H))
    print("path         %d points, %d bytes" % (len(pts), len(path_data)))
    print("sprites      %d entries, %d bytes" % (len(sprite_defs), len(sprite_blob)))
    print("ui           %d panels,  %d bytes" % (len(ui_defs), len(ui_blob)))
    print("spots        %d of %d usable" % (len(SPOTS), len(ALL_SPOTS)))
    print("total resident %d bytes" % (3 * ROW_BYTES * SCREEN_H + len(path_data) + len(sprite_blob) + len(ui_blob)))


if __name__ == "__main__":
    main()
