/* Runs the real src/level1.c on the build host and dumps frames as PGM.
 *
 * The Mac stores bitmaps big-endian; this machine does not, so U32 is
 * substituted with a byte-swapping stand-in before level1.c is included. Every
 * long access in the compositor then behaves exactly as it does on a 68000,
 * while the byte-level routines keep working because they were already written
 * most-significant-byte first. */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <algorithm>

struct BE32 {
    unsigned char b[4];
    operator unsigned long() const {
        return ((unsigned long)b[0] << 24) | ((unsigned long)b[1] << 16) |
               ((unsigned long)b[2] << 8) | (unsigned long)b[3];
    }
    BE32 &operator=(unsigned long v) {
        b[0] = (unsigned char)(v >> 24); b[1] = (unsigned char)(v >> 16);
        b[2] = (unsigned char)(v >> 8);  b[3] = (unsigned char)v;
        return *this;
    }
    BE32 &operator=(const BE32 &o) { memcpy(b, o.b, 4); return *this; }
};
static_assert(sizeof(BE32) == 4, "BE32 must be four bytes");

#define U32 BE32

#include "mac_stubs.h"

QDGlobalsStub qd;

/* ------------------------------------------------------------- fake toolbox */

alignas(4) static unsigned char gFakeScreen[64 * 342];
static long  gTicks = 0;
static long  gFrame = -1;
static Point gMouse = {0, 0};
static Boolean gButton = 0;
static int gScript = 0;
static std::vector<unsigned char *> gResBlobs;
static std::vector<Handle> gResHandles;

long TickCount(void) { gTicks += 4; return gTicks; }
void HideCursor(void) {}
void ShowCursor(void) {}
Boolean GetNextEvent(short, EventRecord *e) {
    /* Hand back a harmless key now and then so the dismiss-on-click wait at the
       end of the level has a way out. */
    static long n = 0;
    if (++n % 500) return 0;
    e->what = 3; e->message = 'a';
    return 1;
}
void SetRect(Rect *r, short l, short t, short rr, short b) { r->left = l; r->top = t; r->right = rr; r->bottom = b; }
void InvertRect(const Rect *) {}
void EraseRect(const Rect *) {}
void FrameRect(const Rect *) {}
void InsetRect(Rect *, short, short) {}
void MoveTo(short, short) {}
void DrawString(ConstStr255Param) {}
short StringWidth(ConstStr255Param s) { return (short)(s[0] * 7); }
void TextFont(short) {}
void TextSize(short) {}
void TextFace(short) {}
void HLock(Handle) {}
void ReleaseResource(Handle) {}

static const char *kResFiles[] = {
    "boston_bg.bin", "boston_tmask.bin", "boston_tart.bin",
    "path.bin", "sprites.bin", "ui.bin",
};

Handle GetResource(long, short id) {
    int i = id - 140;
    if (i < 0 || i >= 6) return 0;
    return gResHandles[i];
}

/* ---------------------------------------------------------- the level itself */

#include "../../src/level1.c"

/* ------------------------------------------------------------------ driving */

static long gDumpEvery = 0;
static long gDumped = 0;
static std::string gOutDir;

static void DumpFrame(long n) {
    char path[512];
    snprintf(path, sizeof path, "%s/frame%04ld.pgm", gOutDir.c_str(), n);
    FILE *f = fopen(path, "wb");
    fprintf(f, "P5\n512 342\n255\n");
    for (int y = 0; y < 342; y++) {
        unsigned char row[512];
        const unsigned char *src = gFakeScreen + y * 64;
        for (int x = 0; x < 512; x++)
            row[x] = (src[x >> 3] & (0x80 >> (x & 7))) ? 0 : 255;
        fwrite(row, 1, 512, f);
    }
    fclose(f);
    gDumped++;
}

static long gWorstDiff = 0;
/* Rough 68000 cost model, only accurate enough to see if a frame fits in the
   66ms a 15fps target allows on a Mac Plus. */
long gCostRows, gCostBlits;
static long gPeakCost, gPeakDraw, gPeakFrame;


/* Repaint the whole field from the current game state and report how many
   pixels disagree with what the incremental renderer left on screen. */
static long VerifyFrame(void) {
    static unsigned char snapshot[sizeof gFakeScreen];
    memcpy(snapshot, gFakeScreen, sizeof snapshot);

    /* gDraw still holds this frame's z-ordered contents, so repainting the
       whole field is just one big composite over the same list. */
    PaintField();
    for (short y = 0; y < 342; y += 32)
        for (short x = 0; x < 448; x += 32)
            Composite(x, y, 32, y + 32 > 342 ? 342 - y : 32);
    if (gPlacementFlashed) FlashFreeSpots();
    if (gCrossOn) XorSprite(kSprCross, gCrossX, gCrossY);
    DrawMoney(gShownMoney);
    for (int n = gLives; n < kStartLives; n++) DrawHeartLost(n);

    long bad = 0;
    for (size_t i = 0; i < sizeof snapshot; i++) {
        unsigned char d = (unsigned char)(snapshot[i] ^ gFakeScreen[i]);
        while (d) { bad += d & 1; d >>= 1; }
    }
    if (bad > gWorstDiff) {
        printf("  frame %ld  cross on=%d at (%d,%d) mouse (%d,%d)\n",
               gFrame, gCrossOn, gCrossX, gCrossY, gMouse.h, gMouse.v);
        for (int i = 0; i < kMaxSnakes; i++)
            if (gSnakes[i].alive)
                printf("  snake %2d pos=%4u at (%3d,%3d) was (%3d,%3d) hp=%d flash=%d\n",
                       i, gSnakes[i].pos, gSnakes[i].x, gSnakes[i].y,
                       gSnakes[i].ox, gSnakes[i].oy, gSnakes[i].hp, gSnakes[i].flash);
        DumpFrame(9996);                                   /* from scratch   */
        static unsigned char diff[sizeof snapshot];
        for (size_t i = 0; i < sizeof snapshot; i++)
            diff[i] = (unsigned char)(snapshot[i] ^ gFakeScreen[i]);
        memcpy(gFakeScreen, snapshot, sizeof snapshot);
        DumpFrame(9997);                                   /* incremental    */
        memcpy(gFakeScreen, diff, sizeof diff);
        DumpFrame(9998);                                   /* disagreements  */
    }
    memcpy(gFakeScreen, snapshot, sizeof snapshot);
    return bad;
}

static long gVerifyEvery = 0, gWorstFrame = -1, gDirSeen = 0;

/* One GetMouse per frame, so this doubles as the frame clock and the script. */
void GetMouse(Point *p) {
    gFrame++;
    if (gDumpEvery && gFrame % gDumpEvery == 0) DumpFrame(gFrame);
    for (int i = 0; i < gNumTurrets; i++) gDirSeen |= 1 << gTurrets[i].dir;
    {
        /* Sample the previous frame's work before it is reset. */
        long cost = gCostRows * 90 + gCostBlits * 55;   /* cycles, ballpark */
        if (cost > gPeakCost) { gPeakCost = cost; gPeakFrame = gFrame; }
        if (gNumDraw > gPeakDraw) gPeakDraw = gNumDraw;
        gCostRows = gCostBlits = 0;
    }
    if (gVerifyEvery && gFrame > 2 && gFrame % gVerifyEvery == 0) {
        long bad = VerifyFrame();
        if (bad > gWorstDiff) { gWorstDiff = bad; gWorstFrame = gFrame; }
    }

    /* Select the shop card, place a turret, and repeat.  The fifth click on
     * the card also exercises the insufficient-funds flash. */
    static const short kBuild[5] = {3, 5, 6, 9, 4};
    gButton = 0;
    if (gScript != 1 && gFrame < 10) {
        int n = (int)(gFrame / 2);
        if (gFrame % 2 == 0 && n < 5) {
            if ((n & 1) == 0) {
                p->h = kCardX + kCardSlotX;
                p->v = kCardY + kCardItemY;
            } else {
                p->h = gSpotX[kBuild[n >> 1]];
                p->v = gSpotY[kBuild[n >> 1]];
            }
            gButton = 1;
            gMouse = *p;
            return;
        }
    }
    if (gScript == 2) {
        /* Park the cursor at each compass point in turn so every gun facing,
           and the turning delay between them, gets exercised. */
        static const short kX[4] = {480, 240, 20, 240};
        static const short kY[4] = {260, 20, 260, 330};
        long q = (gFrame / 40) & 3;
        p->h = kX[q]; p->v = kY[q];
    } else {
        long t = gFrame % 400;
        long i = (t < 200 ? t : 400 - t) * (kPathLen - 1) / 200;
        p->h = gPath[i * 2];
        p->v = gPath[i * 2 + 1];
    }
    gMouse = *p;
}

Boolean Button(void) { return gButton; }

int main(int argc, char **argv) {
    gOutDir = argc > 1 ? argv[1] : ".";
    gDumpEvery = argc > 2 ? atol(argv[2]) : 60;
    std::string dir = argc > 3 ? argv[3] : "src/sprites";
    gScript = argc > 4 ? atoi(argv[4]) : 0;
    gVerifyEvery = argc > 5 ? atol(argv[5]) : 0;

    for (int i = 0; i < 6; i++) {
        std::string p = dir + "/" + kResFiles[i];
        FILE *f = fopen(p.c_str(), "rb");
        if (!f) { fprintf(stderr, "missing %s\n", p.c_str()); return 1; }
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        unsigned char *buf = (unsigned char *)aligned_alloc(4, (size_t)((n + 3) & ~3L));
        if (fread(buf, 1, (size_t)n, f) != (size_t)n) { fprintf(stderr, "short read\n"); return 1; }
        fclose(f);
        /* The path is read as int16 and never as bytes, so it is the one blob
           that has to be flipped for a little-endian host. */
        if (i == 3)
            for (long k = 0; k + 1 < n; k += 2) std::swap(buf[k], buf[k + 1]);
        gResBlobs.push_back(buf);
        unsigned char **h = (unsigned char **)malloc(sizeof(unsigned char *));
        *h = buf;
        gResHandles.push_back(h);
    }

    qd.screenBits.baseAddr = gFakeScreen;
    qd.screenBits.rowBytes = 64;
    SetRect(&qd.screenBits.bounds, 0, 0, 512, 342);
    memset(gFakeScreen, 0, sizeof gFakeScreen);

    Boolean won = RunLevel1();
    DumpFrame(9999);

    /* Residue check: an incrementally drawn screen must match one painted
       from scratch for the same game state. */
    {
        gMapBG = gResBlobs[0]; gTMask = gResBlobs[1]; gTArt = gResBlobs[2];
        gPath = (short *)gResBlobs[3]; gSprites = (U32 *)gResBlobs[4];
        gUiData = gResBlobs[5];
        printf("residue check: %ld stale pixels\n", VerifyFrame());
    }
    printf("peak frame: %ld draw items, ~%ld cycles = %.1f ms of a 66 ms budget (frame %ld)\n",
           gPeakDraw, gPeakCost, gPeakCost / 7833.0, gPeakFrame);
    printf("worst mid-level diff: %ld pixels (frame %ld), gun facings seen: 0x%lx\n",
           gWorstDiff, gWorstFrame, gDirSeen);
    printf("level finished: %s after %ld frames, %ld dumps, %d lives, %d money, %d turrets\n",
           won ? "WON" : "LOST", gFrame, gDumped, gLives, gMoney, gNumTurrets);
    return 0;
}
