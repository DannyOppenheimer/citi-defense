#include <Quickdraw.h>
#include <Fonts.h>
#include <Windows.h>
#include <Menus.h>
#include <TextEdit.h>
#include <Dialogs.h>
#include <Events.h>
#include <Resources.h>
#include <Memory.h>
#include <OSUtils.h>
#include <Files.h>

#include "level1.h"

#define kSaveFileName "\pCitiSave"  /* Pascal string for save file name */

#define kBackgroundRes 128
#define kLockBaseRes 129  /* Lock1-4 resource IDs: 129-132 */
#define kNumLockFrames 4
#define kUnlockDelayTicks 16  /* ~200ms before animation starts */
#define kFrameDelayTicks 6    /* ~100ms between animation frames */
#define kScreenWidth 512
#define kScreenHeight 342
#define kRowBytes 64  /* 512 pixels / 8 bits per byte */
#define kLockWidth 12
#define kLockHeight 15
#define kLockRowBytes 2  /* ceil(12/8) = 2 */

Handle gBackgroundData;
BitMap gBackgroundBitmap;
Handle gLockData[kNumLockFrames];
BitMap gLockBitmaps[kNumLockFrames];
GrafPort gScreenPort;

typedef struct {
    uint8_t level;
} GlobalSaveData;

GlobalSaveData gSaveData;

/* Scene management */
enum {
    kSceneMainMenu = 0,
    kSceneLevel
};
uint8_t gCurrentScene = kSceneMainMenu;
uint8_t gCurrentLevel = 0;

typedef struct {
    uint16_t x;
    uint16_t y;
    uint8_t width;
    uint8_t height;
} BoundingBox;

const BoundingBox MAIN_MENU_LEVEL_BOXES[] = {
    {241, 107, 40, 11}, // Boston
    {220, 136, 53, 11}, // New York
    {212, 159, 66, 12}, // Philadelphia
    {198, 184, 90, 12}, // Washington D.C.
    {184, 252, 52, 12}, // Charlotte
    {133, 267, 43, 11}, // Atlanta
    {151, 328, 34, 11} // Miami
};

#define kNumLevelBoxes 7
#define kClickDelayTicks 10  /* Delay in ticks */

void LoadGlobalSaveData() {
    OSErr err;
    short refNum;
    long count;

    /* Initialize to default (first level unlocked) */
    gSaveData.level = 0;

    /* Try to open existing save file on boot volume (vRefNum 0 = default) */
    err = FSOpen((ConstStr255Param)kSaveFileName, 0, &refNum);
    if (err == noErr) {
        /* File exists, read the data */
        count = sizeof(GlobalSaveData);
        err = FSRead(refNum, &count, &gSaveData);
        FSClose(refNum);
    }
    /* If file doesn't exist (fnfErr), we keep the default values */
}

void SaveGlobalSaveData() {
    OSErr err;
    short refNum;
    long count;

    /* Try to open existing file */
    err = FSOpen((ConstStr255Param)kSaveFileName, 0, &refNum);

    if (err == fnfErr) {
        /* File doesn't exist, create it */
        err = Create((ConstStr255Param)kSaveFileName, 0, 'CITI', 'SAVE');
        if (err == noErr) {
            err = FSOpen((ConstStr255Param)kSaveFileName, 0, &refNum);
        }
    }

    if (err == noErr) {
        /* Write the save data */
        count = sizeof(GlobalSaveData);
        SetFPos(refNum, fsFromStart, 0);  /* Seek to beginning */
        err = FSWrite(refNum, &count, &gSaveData);
        FSClose(refNum);
        FlushVol(NULL, 0);  /* Flush to disk immediately */
    }
}

/* Transition to a level scene */
void GoToLevel(int levelIndex) {
    gCurrentLevel = levelIndex;
    gCurrentScene = kSceneLevel;
    EraseRect(&qd.screenBits.bounds);
}

/* Check if a point is inside a bounding box */
Boolean PointInBox(Point pt, const BoundingBox *box) {
    return (pt.h >= box->x && pt.h < box->x + box->width &&
            pt.v >= box->y && pt.v < box->y + box->height);
}

/* Invert the pixels in a bounding box region */
void InvertBox(const BoundingBox *box) {
    Rect r;
    SetRect(&r, box->x, box->y, box->x + box->width, box->y + box->height);
    InvertRect(&r);
}

/* Check which box was clicked and flash it. Returns the level index, or -1 if
   nothing playable was hit. Levels past the save file's progress stay locked. */
int HandleClick(Point where) {
    int i;
    long finalTicks;

    for (i = 0; i < kNumLevelBoxes; i++) {
        if (PointInBox(where, &MAIN_MENU_LEVEL_BOXES[i])) {
            /* Highlight while mouse is down */
            InvertBox(&MAIN_MENU_LEVEL_BOXES[i]);

            /* Wait for mouse button release */
            while (StillDown())
                ;

            /* Restore after release */
            InvertBox(&MAIN_MENU_LEVEL_BOXES[i]);

            if (i > gSaveData.level)
                return -1;

            /* Short delay before transition */
            Delay(kClickDelayTicks, &finalTicks);
            return i;
        }
    }
    return -1;
}

void InitToolbox() {
    InitGraf(&qd.thePort);  // Initialize QuickDraw
    InitFonts();            // Initialize Font Manager
    InitWindows();          // Initialize Window Manager
    InitMenus();            // Initialize Menu Manager
    TEInit();               // Initialize Text Edit
    InitDialogs(NULL);      // Initialize Dialog Manager
    InitCursor();           // Show arrow cursor for clicking
}

void DrawBackground() {
    if (gBackgroundData) {
        Rect srcRect = gBackgroundBitmap.bounds;
        Rect dstRect = qd.screenBits.bounds;
        CopyBits(&gBackgroundBitmap,
                 &qd.screenBits,
                 &srcRect,
                 &dstRect,
                 srcCopy,
                 NULL);
    }
}

/* Get the destination rect for a lock at button index i */
void GetLockRect(int i, Rect *r) {
    SetRect(r,
            MAIN_MENU_LEVEL_BOXES[i].x + MAIN_MENU_LEVEL_BOXES[i].width + 2,
            MAIN_MENU_LEVEL_BOXES[i].y + (MAIN_MENU_LEVEL_BOXES[i].height - kLockHeight) / 2 + 3,
            MAIN_MENU_LEVEL_BOXES[i].x + MAIN_MENU_LEVEL_BOXES[i].width + 2 + kLockWidth,
            MAIN_MENU_LEVEL_BOXES[i].y + (MAIN_MENU_LEVEL_BOXES[i].height - kLockHeight) / 2 + 3 + kLockHeight);
}

/* Draw a specific lock frame on a single button */
void DrawLockFrame(int button, int frame) {
    Rect srcRect, dstRect;
    SetRect(&srcRect, 0, 0, kLockWidth, kLockHeight);
    GetLockRect(button, &dstRect);
    CopyBits(&gLockBitmaps[frame], &qd.screenBits, &srcRect, &dstRect, srcCopy, NULL);
}

/* Draw Lock1 (fully locked) on all buttons */
void DrawLocks() {
    int i;
    if (!gLockData[0]) return;
    for (i = 0; i < kNumLevelBoxes; i++)
        DrawLockFrame(i, 0);
}

/* Animate unlocking levels 0..gSaveData.level, then erase their locks */
void AnimateUnlock() {
    int i, f;
    long finalTicks;
    Rect dstRect;

    if (!gLockData[0]) return;

    Delay(kUnlockDelayTicks, &finalTicks);

    for (i = 0; i <= gSaveData.level && i < kNumLevelBoxes; i++) {
        for (f = 1; f < kNumLockFrames; f++) {
            Delay(kFrameDelayTicks, &finalTicks);
            DrawLockFrame(i, f);
        }
        /* Erase lock by redrawing background behind it */
        Delay(kFrameDelayTicks, &finalTicks);
        GetLockRect(i, &dstRect);
        if (gBackgroundData)
            CopyBits(&gBackgroundBitmap, &qd.screenBits, &dstRect, &dstRect, srcCopy, NULL);
        else
            EraseRect(&dstRect);
    }
}

/* Repaint the menu, showing a closed lock on everything still locked. */
void DrawMenuScene() {
    int i;
    gCurrentScene = kSceneMainMenu;
    DrawBackground();
    if (gLockData[0]) {
        for (i = 0; i < kNumLevelBoxes; i++)
            if (i > gSaveData.level)
                DrawLockFrame(i, 0);
    }
    InitCursor();
}

int main(int argc, char** argv) {

    InitToolbox();

    // Load saved progress from disk
    LoadGlobalSaveData();

    // Set up a port for drawing to the screen
    OpenPort(&gScreenPort);
    SetPort(&gScreenPort);
    gScreenPort.portBits = qd.screenBits;
    gScreenPort.portRect = qd.screenBits.bounds;

    // Clear the screen
    EraseRect(&qd.screenBits.bounds);

    // Load the raw background bitmap
    gBackgroundData = GetResource('RAWB', kBackgroundRes);
    if (gBackgroundData) {
        HLock(gBackgroundData);
        gBackgroundBitmap.baseAddr = *gBackgroundData;
        gBackgroundBitmap.rowBytes = kRowBytes;
        SetRect(&gBackgroundBitmap.bounds, 0, 0, kScreenWidth, kScreenHeight);
    }

    // Load all 4 lock animation frames
    {
        int f;
        for (f = 0; f < kNumLockFrames; f++) {
            gLockData[f] = GetResource('RAWB', kLockBaseRes + f);
            if (gLockData[f]) {
                HLock(gLockData[f]);
                gLockBitmaps[f].baseAddr = *gLockData[f];
                gLockBitmaps[f].rowBytes = kLockRowBytes;
                SetRect(&gLockBitmaps[f].bounds, 0, 0, kLockWidth, kLockHeight);
            }
        }
    }

    // Draw the background, locks, then animate unlocking
    DrawBackground();
    DrawLocks();
    AnimateUnlock();

    EventRecord event;
    Boolean quit = false;

    // The Main Event Loop
    while (!quit) {
        if (WaitNextEvent(everyEvent, &event, 60, NULL)) {
            switch (event.what) {
                case keyDown:
                    if ((event.message & charCodeMask) == 'q') {
                        quit = true;
                    }
                    break;
                case mouseDown:
                    if (gCurrentScene == kSceneMainMenu) {
                        int level = HandleClick(event.where);
                        if (level == 0) {
                            GoToLevel(level);
                            if (RunLevel1() && gSaveData.level < 1) {
                                gSaveData.level = 1;
                                SaveGlobalSaveData();
                            }
                            DrawMenuScene();
                        }
                        /* The other cities are unlocked but not built yet, so
                           a click on them just falls through. */
                    }
                    break;
            }
        }
    }

    // Clean up
    ClosePort(&gScreenPort);

    return 0;
}
