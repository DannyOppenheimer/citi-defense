/* Citi Defense - Level 1, Boston Common.
 *
 * Everything on the field is drawn by hand straight into screen memory: the
 * Mac Plus cannot afford a CopyBits call per sprite per frame. The map is kept
 * as three 1bpp layers - the street plan, a tree occluder mask, and the tree
 * line art - so a snake can walk behind a canopy without any per-frame region
 * work. Every moving object redraws through one 64px wide scratch window:
 * background, then the sprite, then the trees, then a single pass out to the
 * screen. One write per pixel per frame, so nothing flickers.
 *
 * There is no multiply and no division in the frame loop. Ranges use an
 * octagonal distance approximation, the snakes walk a precomputed pixel table,
 * and bullets move in whole-pixel cardinal steps.
 */

#include <Quickdraw.h>
#include <Fonts.h>
#include <Events.h>
#include <Resources.h>
#include <Memory.h>
#include <OSUtils.h>

#include "generated.h"
#include "level1.h"

/* All bitmap layers are big-endian packed: byte 0 of a long is the leftmost
 * eight pixels. On the 68000 that is just how a long load works. The host-side
 * test harness (tools/hosttest) predefines U32 as a byte-swapping stand-in so
 * the same source can be exercised on a little-endian machine. */
#ifndef U32
typedef unsigned long U32;
#endif

#define kScreenW   512
#define kScreenH   342
#define kRowBytes   64

#define kFrameTicks  4      /* 60 ticks / 4 = 15 fps */

/* ---------------------------------------------------------------- balance */

#define kStartLives   3
#define kStartMoney  10
#define kTurretCost   5
#define kKillReward   1

#define kSnakeHP      2
#define kSnakeSpeed   7     /* quarter path-steps per frame: 1.75 px, ~37s run */
#define kSnakeAnimBit 4     /* wiggle frame flips every 4 frames */
#define kFlashFrames  2     /* frames a snake shows solid black when hit */

#define kRange       88     /* octagonal stand-in for an 80px radius */
#define kFireFlash    3     /* frames the barrel stays extended */
#define kFireCool     6     /* 15 fps / 6 frames = 2.5 volleys per second */
#define kBulletSpeed  8     /* pixels per frame */

#define kMaxSnakes   16
/* Bullets live 11 frames, so the six-frame throttle permits at most two
   simultaneous volleys. */
#define kMaxBullets  (kNumSpots * 2)

/* ---------------------------------------------------------------- layout */

#define kHeartsX     8
#define kHeartsY     4
#define kMoneyX     72
#define kMoneyY      4
#define kMoneyDigitX  20    /* relative to the money panel */
#define kMoneyDigitY   5
#define kMoneyDigitAdv 13

#define kCardX       408
#define kCardY       304
#define kCardSlotX     3
#define kCardSlotAdv  25
#define kCardItemY     3

/* Left of this the player gets the crosshair, right of it the system arrow. */
#define kFieldRight kCardX

enum { kDirE = 0, kDirN, kDirW, kDirS };

/* --------------------------------------------------------------- globals */

static unsigned char *gScreen;
static unsigned char *gMapBG;    /* street plan with the HUD baked in */
static unsigned char *gTMask;    /* tree occluder */
static unsigned char *gTArt;     /* tree line art */
static U32 *gSprites;
static unsigned char *gUiData;
static short         *gPath;     /* kPathLen (x,y) pairs, 1px apart */

static Handle gResBG, gResTM, gResTA, gResSpr, gResUi, gResPath;

/* Scratch window: 64 pixels wide, tall enough for any sprite plus its travel. */
#define kWinBytes 8
#define kWinRows 40
static U32 gWin[kWinRows][2];

typedef struct {
    unsigned short pos;    /* quarter path-steps */
    short  x, y;           /* current centre */
    short  ox, oy;         /* centre last frame */
    unsigned char hp;
    unsigned char flash;
    unsigned char anim;
    unsigned char alive;
} Snake;

typedef struct {
    short x, y;
    short ox, oy;
    unsigned char life;
    unsigned char dir;
    unsigned char alive;
} Bullet;

typedef struct {
    unsigned char spot;
    unsigned char dir;
    unsigned char flash;   /* frames left showing the fired pose */
    short lastSpr;         /* only repaint the gun when its pose changes */
} Turret;

static Snake  gSnakes[kMaxSnakes];
static Bullet gBullets[kMaxBullets];
static Turret gTurrets[kNumSpots];
static unsigned char gNumTurrets;
static signed char   gSpotTurret[kNumSpots];   /* -1 when free */

/* The 10px marker is painted into the background so restores keep it for free;
 * the pixels underneath are stashed here so building can take it away again. */
static unsigned char gSpotPatch[kNumSpots][10 * 4];

static short gLives, gMoney, gWave, gWaveLeft, gSpawnTimer;
static short gShownMoney, gMoneyFlash;
static short gCrossX, gCrossY;
static unsigned char gCrossOn;
static unsigned char gCursorHidden;
static unsigned char gPlacementFlashed;

typedef struct {
    unsigned char count;
    unsigned char interval;   /* frames between spawns */
    unsigned short lead;      /* frames before the wave starts */
} SpawnWave;

static const SpawnWave gWaves[3] = {
    { 3, 60,  30 },   /* introduction: one snake every 4s */
    { 5, 30, 120 },   /* the cluster:  one every 2s, after an 8s breather */
    { 7, 15, 120 },   /* mini swarm:   one every 1s */
};
#define kNumWaves 3
/* kMaxSnakes has to exceed the level total (3+5+7) so a spawn can never fail
   and leave the wave counter waiting on a snake that never appeared. */

/* ------------------------------------------------------------ raw drawing */

/* Draw a sprite into any 64-byte-stride 1bpp buffer. Used for the one-off
 * work: baking the HUD into the background, updating a counter. */
static void DrawSpriteRaw(unsigned char *base, short spr, short x, short y)
{
    const SpriteDef *d = &gSpriteDefs[spr];
    const U32 *art = gSprites + d->artOff;
    const U32 *msk = (d->maskOff == 0xFFFF) ? art : gSprites + d->maskOff;
    unsigned char *dst = base + (long)y * kRowBytes + (x >> 3);
    short sh = x & 7;
    short r;

    for (r = d->h; r > 0; r--) {
        unsigned long a = (unsigned long)art[0] >> sh;
        unsigned long m = (unsigned long)msk[0] >> sh;
        dst[0] = (unsigned char)((dst[0] & ~(m >> 24)) | (a >> 24));
        dst[1] = (unsigned char)((dst[1] & ~(m >> 16)) | (a >> 16));
        dst[2] = (unsigned char)((dst[2] & ~(m >>  8)) | (a >>  8));
        dst[3] = (unsigned char)((dst[3] & ~ m       ) | a        );
        art++; msk++;
        dst += kRowBytes;
    }
}

/* Opaque HUD panel, x must be a multiple of 8. */
static void DrawPanelRaw(unsigned char *base, short id, short x, short y)
{
    const UiDef *u = &gUiDefs[id];
    const unsigned char *src = gUiData + u->off;
    unsigned char *dst = base + (long)y * kRowBytes + (x >> 3);
    short r, c, rb = u->rowBytes;

    for (r = u->h; r > 0; r--) {
        for (c = 0; c < rb; c++) dst[c] = src[c];
        src += rb;
        dst += kRowBytes;
    }
}

/* Knock a byte-aligned block out of a layer, so the trees stay off the HUD. */
static void ClearRaw(unsigned char *base, short x, short y, short w, short h)
{
    unsigned char *dst = base + (long)y * kRowBytes + (x >> 3);
    short r, c, n = (w + 7) >> 3;

    for (r = h; r > 0; r--) {
        for (c = 0; c < n; c++) dst[c] = 0;
        dst += kRowBytes;
    }
}

/* ------------------------------------------------------- window compositor */

/* Everything visible on the field this frame, back to front. Each moving
 * object rebuilds its own rectangle, and rebuilding means replaying every
 * entry on this list that lands inside it - otherwise a turret redrawing its
 * 20x20 box would take a bite out of a snake walking past. */
typedef struct {
    short spr;
    short x, y;
} DrawItem;

#define kMaxDraw (kMaxSnakes + kNumSpots + kMaxBullets)
static DrawItem gDraw[kMaxDraw];
static short gNumDraw;

static void AddDraw(short spr, short x, short y)
{
    if (gNumDraw >= kMaxDraw) return;
    gDraw[gNumDraw].spr = spr;
    gDraw[gNumDraw].x = x;
    gDraw[gNumDraw].y = y;
    gNumDraw++;
}

/* Blit one sprite into the scratch window, byte aligned, clipped to it. The
 * shift is never more than 7 because the byte offset carries the rest. */
static void BlitWin(short spr, short sx, short sy, short wx, short wy, short rh)
{
    const SpriteDef *d = &gSpriteDefs[spr];
    const U32 *art = gSprites + d->artOff;
    const U32 *msk = (d->maskOff == 0xFFFF) ? art : gSprites + d->maskOff;
    short off = sx - wx + 32;        /* biased so a negative offset still shifts right */
    short bo  = (off >> 3) - 4;      /* first window byte the sprite touches */
    short sh  = off & 7;
    short y0  = sy - wy;
    short n   = d->h;
    short r;
    unsigned char *row;

    if (y0 < 0) { n += y0; art -= y0; msk -= y0; y0 = 0; }
    if (y0 + n > rh) n = rh - y0;
    if (n <= 0 || bo >= kWinBytes || bo <= -4) return;

    row = (unsigned char *)gWin + y0 * kWinBytes;

    if (bo >= 0 && bo <= kWinBytes - 4) {
        row += bo;
        for (r = n; r > 0; r--) {
            unsigned long a = (unsigned long)*art++ >> sh;
            unsigned long m = (unsigned long)*msk++ >> sh;
            row[0] = (unsigned char)((row[0] & ~(m >> 24)) | (a >> 24));
            row[1] = (unsigned char)((row[1] & ~(m >> 16)) | (a >> 16));
            row[2] = (unsigned char)((row[2] & ~(m >>  8)) | (a >>  8));
            row[3] = (unsigned char)((row[3] & ~ m       ) | a        );
            row += kWinBytes;
        }
    } else {
        for (r = n; r > 0; r--) {
            unsigned long a = (unsigned long)*art++ >> sh;
            unsigned long m = (unsigned long)*msk++ >> sh;
            short c;
            for (c = 0; c < 4; c++) {
                short i = bo + c;
                if (i >= 0 && i < kWinBytes) {
                    short s = 24 - (c << 3);
                    row[i] = (unsigned char)((row[i] & ~(unsigned char)(m >> s)) |
                                             (unsigned char)(a >> s));
                }
            }
            row += kWinBytes;
        }
    }
}

/* Rebuild the rectangle (rx,ry,rw,rh) and push it to the screen in one pass:
 * street plan, then every draw item that reaches into it, then the trees. */
static void Composite(short rx, short ry, short rw, short rh)
{
    short wx = rx & ~15;
    short l, rgt, r, nl, k;
    unsigned long m0, m1;
    long off;
    const U32 *bp, *tm, *ta;
    U32 *wp, *dp;

    if (ry < 0) { rh += ry; ry = 0; }
    if (ry + rh > kScreenH) rh = kScreenH - ry;
    if (rh <= 0) return;
    if (rh > kWinRows) rh = kWinRows;
    /* The window is a fixed 64px, so it has to start on screen and end on it. */
    if (rx < 0 || rx > 447) return;
    if (rx + rw > kScreenW) rw = kScreenW - rx;
    if (rw <= 0) return;

    l   = rx - wx;          /* 0..15 */
    rgt = l + rw;           /* 1..64 */

    m0 = 0xFFFFFFFFUL >> l;
    if (rgt >= 64) {
        m1 = 0xFFFFFFFFUL;
    } else if (rgt > 32) {
        m1 = ~(0xFFFFFFFFUL >> (rgt - 32));
    } else {
        m1 = 0;
        if (rgt < 32) m0 &= ~(0xFFFFFFFFUL >> rgt);
    }
    nl = m1 ? 2 : 1;

    off = (long)ry * kRowBytes + (wx >> 3);
    bp = (const U32 *)(gMapBG + off);
    tm = (const U32 *)(gTMask + off);
    ta = (const U32 *)(gTArt  + off);

    /* 1. street plan */
    wp = &gWin[0][0];
    for (r = rh; r > 0; r--) {
        wp[0] = bp[0];
        if (nl > 1) wp[1] = bp[1];
        wp += 2;
        bp = (const U32 *)((const char *)bp + kRowBytes);
    }

    /* 2. every sprite that overlaps this window, in z-order */
    for (k = 0; k < gNumDraw; k++) {
        const DrawItem *it = &gDraw[k];
        const SpriteDef *d = &gSpriteDefs[it->spr];
        if (it->x >= wx + 64 || it->x + d->w <= wx) continue;
        if (it->y >= ry + rh || it->y + d->h <= ry) continue;
        BlitWin(it->spr, it->x, it->y, wx, ry, rh);
    }

    /* 3. trees over the top. tart is a subset of tmask, so a zero mask word
     *    means there is genuinely nothing to draw in those 32 pixels. */
    wp = &gWin[0][0];
    for (r = rh; r > 0; r--) {
        unsigned long m = tm[0];
        if (m) wp[0] = (wp[0] & ~m) | ta[0];
        if (nl > 1) { m = tm[1]; if (m) wp[1] = (wp[1] & ~m) | ta[1]; }
        wp += 2;
        tm = (const U32 *)((const char *)tm + kRowBytes);
        ta = (const U32 *)((const char *)ta + kRowBytes);
    }

    /* 4. one pass out to the screen, edge-masked so neighbours survive */
    dp = (U32 *)(gScreen + off);
    wp = &gWin[0][0];
    if (nl > 1) {
        for (r = rh; r > 0; r--) {
            dp[0] = (dp[0] & ~m0) | (wp[0] & m0);
            dp[1] = (dp[1] & ~m1) | (wp[1] & m1);
            wp += 2;
            dp = (U32 *)((char *)dp + kRowBytes);
        }
    } else {
        for (r = rh; r > 0; r--) {
            dp[0] = (dp[0] & ~m0) | (wp[0] & m0);
            wp += 2;
            dp = (U32 *)((char *)dp + kRowBytes);
        }
    }
}

/* Rebuild the union of where something was and where it is now, so a move
 * costs one screen write instead of an erase followed by a draw. */
static void Redraw(short ox, short oy, short nx, short ny, short w, short h)
{
    short rx = ox < nx ? ox : nx;
    short ry = oy < ny ? oy : ny;
    short dx = ox < nx ? nx - ox : ox - nx;
    short dy = oy < ny ? ny - oy : oy - ny;

    if (dx + w <= 48 && dy + h <= kWinRows) {
        Composite(rx, ry, dx + w, dy + h);
    } else {
        Composite(ox, oy, w, h);
        Composite(nx, ny, w, h);
    }
}

/* The crosshair is XORed straight onto the screen and XORed off again at the
 * top of the next frame. That keeps it out of the compositor entirely, so it
 * can never scrub a snake it happens to be sitting on. */
static void XorSprite(short spr, short x, short y)
{
    const SpriteDef *d = &gSpriteDefs[spr];
    const U32 *art = gSprites + d->artOff;
    unsigned char *dst = gScreen + (long)y * kRowBytes + (x >> 3);
    short sh = x & 7;
    short r;

    for (r = d->h; r > 0; r--) {
        unsigned long a = (unsigned long)*art++ >> sh;
        dst[0] ^= (unsigned char)(a >> 24);
        dst[1] ^= (unsigned char)(a >> 16);
        dst[2] ^= (unsigned char)(a >>  8);
        dst[3] ^= (unsigned char)a;
        dst += kRowBytes;
    }
}


/* ------------------------------------------------------------------- HUD */

static void DrawMoney(short v)
{
    if (v > 99) v = 99;
    DrawSpriteRaw(gScreen, kSprDigit0 + (v / 10),
                  kMoneyX + kMoneyDigitX, kMoneyY + kMoneyDigitY);
    DrawSpriteRaw(gScreen, kSprDigit0 + (v % 10),
                  kMoneyX + kMoneyDigitX + kMoneyDigitAdv, kMoneyY + kMoneyDigitY);
}

static void DrawHeartLost(short n)
{
    DrawSpriteRaw(gScreen, kSprHeartoff,
                  kHeartsX + kHeartX0 + n * kHeartAdv, kHeartsY + kHeartY0);
}

static void FlashMoney(void)
{
    Rect r;
    SetRect(&r, kMoneyX, kMoneyY, kMoneyX + gUiDefs[kUiMoney].w,
            kMoneyY + gUiDefs[kUiMoney].h);
    InvertRect(&r);
}

/* Paint the panels into the background layer, not onto the screen, so any
 * compositing window that strays over them restores them correctly. */
static void BakeHud(void)
{
    short i;

    DrawPanelRaw(gMapBG, kUiHearts, kHeartsX, kHeartsY);
    ClearRaw(gTMask, kHeartsX, kHeartsY, gUiDefs[kUiHearts].w, gUiDefs[kUiHearts].h);
    ClearRaw(gTArt,  kHeartsX, kHeartsY, gUiDefs[kUiHearts].w, gUiDefs[kUiHearts].h);

    DrawPanelRaw(gMapBG, kUiMoney, kMoneyX, kMoneyY);
    ClearRaw(gTMask, kMoneyX, kMoneyY, gUiDefs[kUiMoney].w, gUiDefs[kUiMoney].h);
    ClearRaw(gTArt,  kMoneyX, kMoneyY, gUiDefs[kUiMoney].w, gUiDefs[kUiMoney].h);

    DrawPanelRaw(gMapBG, kUiCard, kCardX, kCardY);
    ClearRaw(gTMask, kCardX, kCardY, gUiDefs[kUiCard].w, gUiDefs[kUiCard].h);
    ClearRaw(gTArt,  kCardX, kCardY, gUiDefs[kUiCard].w, gUiDefs[kUiCard].h);
    DrawSpriteRaw(gMapBG, kSprGunE0, kCardX + kCardSlotX, kCardY + kCardItemY);
    for (i = 1; i < 4; i++)
        DrawSpriteRaw(gMapBG, kSprQmark,
                      kCardX + kCardSlotX + i * kCardSlotAdv,
                      kCardY + kCardItemY);
}

/* ---------------------------------------------------------- troop markers */

static void StashSpot(short i, unsigned char save)
{
    short x = (gSpotX[i] - 5) >> 3;
    short y = gSpotY[i] - 5;
    unsigned char *bg = gMapBG + (long)y * kRowBytes + x;
    unsigned char *pt = gSpotPatch[i];
    short r, c;

    for (r = 0; r < 10; r++) {
        for (c = 0; c < 4; c++) {
            if (save) pt[c] = bg[c]; else bg[c] = pt[c];
        }
        pt += 4;
        bg += kRowBytes;
    }
}

static void BakeSpots(void)
{
    short i;
    for (i = 0; i < kNumSpots; i++) {
        gSpotTurret[i] = -1;
        StashSpot(i, 1);
        DrawSpriteRaw(gMapBG, kSprSpot, gSpotX[i] - 5, gSpotY[i] - 5);
    }
}

static void FlashFreeSpots(void)
{
    short i, r;
    for (i = 0; i < kNumSpots; i++) {
        short x;
        unsigned long m;
        unsigned char *dst;
        if (gSpotTurret[i] >= 0) continue;
        x = gSpotX[i] - 5;
        m = 0xFFC00000UL >> (x & 7);       /* ten inverse pixels */
        dst = gScreen + (long)(gSpotY[i] - 5) * kRowBytes + (x >> 3);
        for (r = 0; r < 10; r++) {
            dst[0] ^= (unsigned char)(m >> 24);
            dst[1] ^= (unsigned char)(m >> 16);
            dst[2] ^= (unsigned char)(m >> 8);
            dst += kRowBytes;
        }
    }
}

static void FlashPlacement(void)
{
    FlashFreeSpots();
    FlashMoney();
}

/* ------------------------------------------------------------ whole screen */

static void PaintField(void)
{
    const U32 *bp = (const U32 *)gMapBG;
    const U32 *tm = (const U32 *)gTMask;
    const U32 *ta = (const U32 *)gTArt;
    U32 *dp = (U32 *)gScreen;
    short r, c;

    for (r = 0; r < kScreenH; r++) {
        for (c = 0; c < 16; c++) {
            unsigned long m = tm[c];
            dp[c] = m ? ((bp[c] & ~m) | ta[c]) : bp[c];
        }
        bp += 16; tm += 16; ta += 16; dp += 16;
    }
}

/* ------------------------------------------------------------- game logic */

static short Quadrant(short dx, short dy)
{
    short a = dx < 0 ? -dx : dx;
    short b = dy < 0 ? -dy : dy;
    if (a > b) return dx > 0 ? kDirE : kDirW;
    return dy > 0 ? kDirS : kDirN;
}

static void SpawnSnake(void)
{
    short i;
    for (i = 0; i < kMaxSnakes; i++) {
        Snake *s = &gSnakes[i];
        if (s->alive) continue;
        s->pos   = 0;
        s->x     = gPath[0];
        s->y     = gPath[1];
        s->ox    = s->x;
        s->oy    = s->y;
        s->hp    = kSnakeHP;
        s->flash = 0;
        s->anim  = 0;
        s->alive = 1;
        return;
    }
}

/* Rectangles left behind by anything that died this frame. They cannot be
 * composited on the spot because the draw list is still being assembled. */
static short gErase[kMaxSnakes + kMaxBullets][4];
static short gNumErase;

static void AddErase(short x, short y, short w, short h)
{
    if (gNumErase >= (short)(sizeof gErase / sizeof gErase[0])) return;
    gErase[gNumErase][0] = x; gErase[gNumErase][1] = y;
    gErase[gNumErase][2] = w; gErase[gNumErase][3] = h;
    gNumErase++;
}

static void KillSnake(Snake *s)
{
    s->alive = 0;
    AddErase(s->x - 7, s->y - 7, 15, 15);
}

static void FireTurret(Turret *t)
{
    short i;

    for (i = 0; i < kMaxBullets; i++) {
        Bullet *b = &gBullets[i];
        if (b->alive) continue;
        b->x = b->ox = gSpotX[t->spot];
        b->y = b->oy = gSpotY[t->spot];
        b->life = (kRange + kBulletSpeed - 1) / kBulletSpeed;
        b->dir = t->dir;
        b->alive  = 1;
        t->flash  = kFireFlash;
        return;
    }
}

static void UpdateTurret(Turret *t, short mx, short my)
{
    short tx = gSpotX[t->spot];
    short ty = gSpotY[t->spot];

    if (t->flash) t->flash--;
    t->dir = (unsigned char)Quadrant(mx - tx, my - ty);
}

static void BuildTurret(short spot)
{
    Turret *t = &gTurrets[gNumTurrets++];
    t->spot  = (unsigned char)spot;
    t->dir   = kDirE;
    t->flash = 0;
    t->lastSpr = -1;
    gSpotTurret[spot] = (signed char)(gNumTurrets - 1);

    /* Take the marker back out of the background; the gun stands there now. */
    StashSpot(spot, 0);
    gMoney -= kTurretCost;
}

/* --------------------------------------------------------------- messages */

static void ShowMessage(ConstStr255Param msg)
{
    Rect r;
    short w;

    TextFont(0);
    TextSize(12);
    TextFace(bold);
    w = StringWidth(msg);
    SetRect(&r, 256 - (w >> 1) - 16, 150, 256 + (w >> 1) + 16, 186);
    EraseRect(&r);
    FrameRect(&r);
    InsetRect(&r, 3, 3);
    FrameRect(&r);
    MoveTo(256 - (w >> 1), 173);
    DrawString(msg);
    TextFace(0);
}

/* ------------------------------------------------------------------ setup */

static Boolean LoadLevel(void)
{
    gResBG   = GetResource('RAWB', 140);
    gResTM   = GetResource('RAWB', 141);
    gResTA   = GetResource('RAWB', 142);
    gResPath = GetResource('RAWB', 143);
    gResSpr  = GetResource('RAWB', 144);
    gResUi   = GetResource('RAWB', 145);
    if (!gResBG || !gResTM || !gResTA || !gResPath || !gResSpr || !gResUi)
        return false;

    HLock(gResBG); HLock(gResTM); HLock(gResTA);
    HLock(gResPath); HLock(gResSpr); HLock(gResUi);

    gMapBG   = (unsigned char *)*gResBG;
    gTMask   = (unsigned char *)*gResTM;
    gTArt    = (unsigned char *)*gResTA;
    gPath    = (short *)*gResPath;
    gSprites = (U32 *)*gResSpr;
    gUiData  = (unsigned char *)*gResUi;
    gScreen  = (unsigned char *)qd.screenBits.baseAddr;
    return true;
}

static void UnloadLevel(void)
{
    /* The background layers are edited in place, so throw the copies away and
     * let the next visit read them fresh off the disk. */
    ReleaseResource(gResBG);
    ReleaseResource(gResTM);
    ReleaseResource(gResTA);
    ReleaseResource(gResPath);
    ReleaseResource(gResSpr);
    ReleaseResource(gResUi);
    gMapBG = gTMask = gTArt = gUiData = 0;
}

static void ResetState(void)
{
    short i;
    for (i = 0; i < kMaxSnakes; i++) gSnakes[i].alive = 0;
    for (i = 0; i < kMaxBullets; i++) gBullets[i].alive = 0;
    gNumTurrets = 0;
    gLives      = kStartLives;
    gMoney      = kStartMoney;
    gShownMoney = -1;
    gMoneyFlash = 0;
    gWave       = 0;
    gWaveLeft   = gWaves[0].count;
    gSpawnTimer = (short)gWaves[0].lead;
    gCrossOn    = 0;
    gCursorHidden = 0;
    gPlacementFlashed = 0;
}

/* ------------------------------------------------------------- main loop */

Boolean RunLevel1(void)
{
    EventRecord event;
    Point mouse;
    long nextFrame;
    short i, livesShown = kStartLives;
    unsigned char flashPhase = 0, fireCool = 0;
    Boolean wasDown = false, placing = false;
    Boolean moneyFlashed = false;
    Boolean quit = false, won = false;

    if (!LoadLevel()) return false;

    ResetState();

    /* The field goes straight into screen memory, which the cursor manager
     * knows nothing about. Take the arrow down before the first of those
     * writes: HideCursor puts back the pixels that were saved from under the
     * cursor, so hiding it any later stamps a cursor shaped hole into the map
     * exactly where the player clicked BOSTON on the menu. */
    HideCursor();
    gCursorHidden = 1;

    BakeHud();
    BakeSpots();
    PaintField();
    DrawMoney(gMoney);
    gShownMoney = gMoney;

    nextFrame = TickCount();

    while (!quit) {
        short alive = 0;
        Boolean shoot = false;

        /* Keyboard is only used to bail out. */
        while (GetNextEvent(keyDownMask | autoKeyMask, &event)) {
            char c = (char)(event.message & charCodeMask);
            if (c == 'q' || c == 27) { quit = true; won = false; }
        }
        if (quit) break;

        {
            long now = TickCount();
            if (now - nextFrame < 0) continue;
            /* If a frame overran badly, resync rather than sprinting to catch up. */
            nextFrame = (now - nextFrame > 30) ? now + kFrameTicks
                                               : nextFrame + kFrameTicks;
        }

        GetMouse(&mouse);

        /* Take the reticle off before anything else touches the screen. */
        if (gCrossOn) { XorSprite(kSprCross, gCrossX, gCrossY); gCrossOn = 0; }

        /* --- input ------------------------------------------------------ */
        {
            Boolean down = Button();
            if (fireCool) fireCool--;
            if (down && !fireCool) {
                shoot = true;
                fireCool = kFireCool;
            }
            if (down && !wasDown) {
                if (placing) {
                    for (i = 0; i < kNumSpots; i++) {
                        short dx = mouse.h - gSpotX[i];
                        short dy = mouse.v - gSpotY[i];
                        if (dx < 0) dx = -dx;
                        if (dy < 0) dy = -dy;
                        if (dx > 11 || dy > 11) continue;
                        if (gSpotTurret[i] < 0) {
                            BuildTurret(i);
                            placing = false;
                        }
                        break;
                    }
                } else if (mouse.h >= kCardX + kCardSlotX &&
                           mouse.h < kCardX + kCardSlotX + kCardSlotAdv &&
                           mouse.v >= kCardY &&
                           mouse.v < kCardY + gUiDefs[kUiCard].h) {
                    if (gMoney >= kTurretCost) {
                        if (moneyFlashed) {
                            FlashMoney();
                            moneyFlashed = false;
                        }
                        gMoneyFlash = 0;
                        placing = true;
                        flashPhase = 0;
                    } else {
                        if (moneyFlashed) {
                            FlashMoney();
                            moneyFlashed = false;
                        }
                        gMoneyFlash = 8;
                        flashPhase = 0;
                    }
                }
            }
            wasDown = down;
        }

        if (!placing && gPlacementFlashed) {
            FlashPlacement();
            gPlacementFlashed = 0;
        }

        /* --- update ------------------------------------------------------
           Bullets land first, so anything they kill is gone before the draw
           list is assembled - otherwise a dead snake would be replayed into
           the very rectangle meant to erase it. */
        gNumDraw  = 0;
        gNumErase = 0;

        for (i = 0; i < kMaxBullets; i++) {
            Bullet *b = &gBullets[i];
            short j;
            if (!b->alive) continue;
            b->ox = b->x; b->oy = b->y;
            if (b->dir == kDirE) b->x += kBulletSpeed;
            else if (b->dir == kDirW) b->x -= kBulletSpeed;
            else if (b->dir == kDirN) b->y -= kBulletSpeed;
            else b->y += kBulletSpeed;

            for (j = 0; j < kMaxSnakes; j++) {
                Snake *s = &gSnakes[j];
                short dx, dy;
                if (!s->alive) continue;
                dx = s->x - b->x; if (dx < 0) dx = -dx;
                dy = s->y - b->y; if (dy < 0) dy = -dy;
                if (dx > 7 || dy > 7) continue;
                b->alive = 0;
                if (--s->hp == 0) {
                    gMoney += kKillReward;
                    KillSnake(s);
                } else {
                    s->flash = kFlashFrames;
                }
                break;
            }
            if (b->alive && --b->life == 0) b->alive = 0;
            if (!b->alive) AddErase(b->ox, b->oy, 2, 1);
        }

        for (i = 0; i < kMaxSnakes; i++) {
            Snake *s = &gSnakes[i];
            short idx, spr;
            if (!s->alive) continue;

            s->ox = s->x;
            s->oy = s->y;
            s->pos += kSnakeSpeed;
            idx = (short)(s->pos >> 2);
            if (idx >= kPathLen) {
                /* Reached the bottom of the map - that costs a heart. */
                KillSnake(s);
                if (gLives > 0) gLives--;
                continue;
            }
            s->x = gPath[idx << 1];
            s->y = gPath[(idx << 1) + 1];
            s->anim++;
            if (s->flash) s->flash--;

            spr = (s->anim & kSnakeAnimBit) ? kSprSnake2 : kSprSnake1;
            if (s->flash) spr++;              /* solid silhouette, just hit */
            AddDraw(spr, s->x - 7, s->y - 7);
            alive++;
        }

        for (i = 0; i < gNumTurrets; i++) {
            Turret *t = &gTurrets[i];
            UpdateTurret(t, mouse.h, mouse.v);
            if (shoot) FireTurret(t);
            AddDraw(kSprGunE0 + (t->dir << 1) + (t->flash ? 1 : 0),
                    gSpotX[t->spot] - 10, gSpotY[t->spot] - 10);
        }

        /* Turrets can have added bullets, so list them last and on top. */
        for (i = 0; i < kMaxBullets; i++)
            if (gBullets[i].alive)
                AddDraw(kSprBullet, gBullets[i].x, gBullets[i].y);

        /* --- draw: one screen write per dirty rectangle ------------------ */
        for (i = 0; i < gNumErase; i++)
            Composite(gErase[i][0], gErase[i][1], gErase[i][2], gErase[i][3]);

        for (i = 0; i < kMaxSnakes; i++) {
            Snake *s = &gSnakes[i];
            if (!s->alive) continue;
            Redraw(s->ox - 7, s->oy - 7, s->x - 7, s->y - 7, 15, 15);
        }

        for (i = 0; i < gNumTurrets; i++) {
            /* A gun only needs repainting when its pose changes; if a snake
               walks past, that snake's own rectangle redraws the gun anyway. */
            Turret *t = &gTurrets[i];
            short spr = kSprGunE0 + (t->dir << 1) + (t->flash ? 1 : 0);
            if (spr == t->lastSpr) continue;
            t->lastSpr = spr;
            Composite(gSpotX[t->spot] - 10, gSpotY[t->spot] - 10, 20, 20);
        }

        for (i = 0; i < kMaxBullets; i++) {
            Bullet *b = &gBullets[i];
            if (!b->alive) continue;
            Redraw(b->ox, b->oy, b->x, b->y, 2, 1);
        }

        /* --- HUD -------------------------------------------------------- */
        {
            short shown = (placing || gMoneyFlash) ? kTurretCost : gMoney;
            if (shown != gShownMoney) {
                DrawMoney(shown);
                gShownMoney = shown;
            }
        }
        while (livesShown > gLives) {
            livesShown--;
            DrawHeartLost(livesShown);
        }

        /* --- crosshair, XORed on last and off again next frame ----------- */
        {
            Boolean inField = (mouse.h >= 0 && mouse.h < kFieldRight &&
                               mouse.v >= 0 && mouse.v < kScreenH);
            if (inField) {
                short nx = mouse.h - 6, ny = mouse.v - 6;
                if (nx < 0) nx = 0;
                else if (nx > kFieldRight - 16) nx = kFieldRight - 16;
                if (ny < 0) ny = 0; else if (ny > kScreenH - 13) ny = kScreenH - 13;
                if (!gCursorHidden) { HideCursor(); gCursorHidden = 1; }
                XorSprite(kSprCross, nx, ny);
                gCrossX = nx; gCrossY = ny; gCrossOn = 1;
            } else if (gCursorHidden) {
                ShowCursor();
                gCursorHidden = 0;
            }
        }

        if (placing) {
            if ((flashPhase++ & 3) == 0) {
                FlashPlacement();
                gPlacementFlashed ^= 1;
            }
        } else if (gMoneyFlash) {
            if ((flashPhase++ & 1) == 0) {
                FlashMoney();
                moneyFlashed = !moneyFlashed;
            }
            if (--gMoneyFlash == 0 && moneyFlashed) {
                FlashMoney();
                moneyFlashed = false;
            }
        }

        /* --- spawning --------------------------------------------------- */
        if (gWave < kNumWaves) {
            if (gSpawnTimer > 0) {
                gSpawnTimer--;
            } else if (gWaveLeft > 0) {
                SpawnSnake();
                if (--gWaveLeft > 0) {
                    gSpawnTimer = (short)gWaves[gWave].interval;
                } else if (++gWave < kNumWaves) {
                    gWaveLeft   = (short)gWaves[gWave].count;
                    gSpawnTimer = (short)gWaves[gWave].lead;
                }
            }
        }

        /* --- end of level ----------------------------------------------- */
        if (gLives == 0) { quit = true; won = false; }
        else if (gWave >= kNumWaves && alive == 0) {
            quit = true; won = true;
        }
    }

    if (gCrossOn) { XorSprite(kSprCross, gCrossX, gCrossY); gCrossOn = 0; }
    if (gPlacementFlashed) FlashPlacement();
    if (moneyFlashed) FlashMoney();
    if (gCursorHidden) { ShowCursor(); gCursorHidden = 0; }
    ShowMessage(won ? "\pBOSTON SECURED" : "\pBOSTON HAS FALLEN");

    /* Wait for a click to dismiss. */
    while (Button()) ;
    while (!Button()) {
        if (GetNextEvent(keyDownMask, &event)) break;
    }
    while (Button()) ;

    UnloadLevel();
    return won;
}
