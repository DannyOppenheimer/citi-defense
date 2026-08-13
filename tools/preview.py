#!/usr/bin/env python3
"""Render a mock frame of level 1 using the same layers and coordinates the
Mac build uses, so placement can be checked without booting an emulator."""

import os
import sys
import numpy as np
from PIL import Image

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import mkassets as A  # noqa: E402

W, H = 512, 342

# ---- layout, mirrored in src/main.c -------------------------------------
HEARTS_X, HEARTS_Y = 8, 4
MONEY_X, MONEY_Y = 72, 4
MONEY_DIGIT_X, MONEY_DIGIT_Y = 20, 5      # relative to the money panel
MONEY_DIGIT_ADV = 12

CARD_X, CARD_Y0, CARD_STRIDE = 416, 208, 32
CARD_GUN_X, CARD_ITEM_Y = 16, 3
CARD_COIN_X, CARD_PRICE_X = 44, 59
CARD_QM_X = (10, 34, 58)
CARD_QM_Y = 4

HEART_X0, HEART_ADV, HEART_W = 3, 19, 15   # erase box inside the hearts panel
HEART_Y0, HEART_H = 6, 19


def blit(dst, art, x, y, mask=None):
    h, w = art.shape
    y0, y1 = max(0, y), min(H, y + h)
    x0, x1 = max(0, x), min(W, x + w)
    if y0 >= y1 or x0 >= x1:
        return
    a = art[y0 - y:y1 - y, x0 - x:x1 - x]
    if mask is None:
        dst[y0:y1, x0:x1] = a
    else:
        m = mask[y0 - y:y1 - y, x0 - x:x1 - x]
        dst[y0:y1, x0:x1] = (dst[y0:y1, x0:x1] & ~m) | a


def main():
    bg, tmask, tart = A.build_map()
    pts, _ = A.build_path()

    load = lambda n: A.load_bw(os.path.join(A.TEMP, n))
    sil = A.silhouette

    snake = [(load("Snake1.png"), sil(load("Snake1.png"))),
             (load("Snake2.png"), sil(load("Snake2.png")))]
    gunE = load("Gun1.png")
    gunN = load("Gun1Up.png")
    guns = {"E": gunE, "N": gunN, "W": np.ascontiguousarray(np.fliplr(gunE)),
            "S": np.ascontiguousarray(np.flipud(gunN))}
    spot = load("TroopSpot.png")
    qm = load("QuestionMark.png")
    mc = load("MoneyCounter.png")
    coin = np.ascontiguousarray(mc[5:25, 4:17])
    nums = load("Numbers.png")
    digit = lambda d: np.ascontiguousarray(nums[(9 if d == 0 else d - 1) * 20:][:20])
    cross_a, cross_m = A.crosshair()

    scr = bg.copy()

    # troop markers and a few built turrets
    built = {0: "S", 5: "E", 9: "N"}
    for i, (cx, cy) in enumerate(A.SPOTS):
        blit(scr, spot, cx - 5, cy - 5, sil(spot))
    for i, d in built.items():
        cx, cy = A.SPOTS[i]
        blit(scr, guns[d], cx - 10, cy - 10, sil(guns[d]))

    # snakes strung along the path
    for k, idx in enumerate((40, 150, 300, 470, 620, 780, 900)):
        x, y = pts[min(idx, len(pts) - 1)]
        a, m = snake[k & 1]
        blit(scr, a, int(x) - 7, int(y) - 7, m)

    # bullets
    for bx, by in ((300, 210), (250, 230), (150, 280)):
        scr[by, bx:bx + 2] = True

    # trees go over everything on the field
    scr = (scr & ~tmask) | tart

    # HUD sits on top of the map
    hearts = load("Hearts.png")
    blit(scr, hearts, HEARTS_X, HEARTS_Y)
    # one heart lost
    scr[HEARTS_Y + HEART_Y0:HEARTS_Y + HEART_Y0 + HEART_H,
        HEARTS_X + HEART_X0 + 2 * HEART_ADV:HEARTS_X + HEART_X0 + 2 * HEART_ADV + HEART_W] = False

    blit(scr, mc, MONEY_X, MONEY_Y)
    for i, d in enumerate((1, 3)):
        blit(scr, digit(d), MONEY_X + MONEY_DIGIT_X + i * MONEY_DIGIT_ADV, MONEY_Y + MONEY_DIGIT_Y)

    card = load("ShopCard.png")
    for c in range(4):
        cy = CARD_Y0 + c * CARD_STRIDE
        blit(scr, card, CARD_X, cy)
        if c == 0:
            blit(scr, guns["E"], CARD_X + CARD_GUN_X, cy + CARD_ITEM_Y, sil(guns["E"]))
            blit(scr, coin, CARD_X + CARD_COIN_X, cy + CARD_ITEM_Y, sil(coin))
            blit(scr, digit(5), CARD_X + CARD_PRICE_X, cy + CARD_ITEM_Y)
        else:
            for qx in CARD_QM_X:
                blit(scr, qm, CARD_X + qx, cy + CARD_QM_Y, sil(qm))

    blit(scr, cross_a, 300 - 6, 150 - 6, cross_m)

    out = os.path.join(os.environ.get("PREVIEW_DIR", "/tmp"), "level1_preview.png")
    Image.fromarray(np.where(scr, 0, 255).astype("uint8")).save(out)
    print(out)


if __name__ == "__main__":
    main()
