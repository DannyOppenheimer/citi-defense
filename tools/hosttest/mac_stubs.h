/* Minimum Toolbox surface needed to run src/level1.c on the build host. */
#ifndef MAC_STUBS_H
#define MAC_STUBS_H
#include <stdint.h>
#include <string.h>

typedef unsigned char Boolean;
#ifndef __cplusplus
#define true 1
#define false 0
#endif
typedef unsigned char **Handle;
/* Plain char so the harness can pass ordinary literals; the \p prefix that
   Retro68 understands degrades to a stray leading character here. */
typedef const char *ConstStr255Param;

typedef struct { short v, h; } Point;
typedef struct { short top, left, bottom, right; } Rect;
typedef struct { void *baseAddr; short rowBytes; Rect bounds; } BitMapStub;
typedef struct { BitMapStub screenBits; } QDGlobalsStub;
extern QDGlobalsStub qd;

typedef struct { short what; long message; long when; Point where; short modifiers; } EventRecord;

enum { keyDownMask = 8, autoKeyMask = 32, charCodeMask = 0xFF, bold = 1 };

extern long  TickCount(void);
extern void  GetMouse(Point *p);
extern Boolean Button(void);
extern Boolean GetNextEvent(short mask, EventRecord *e);
extern void  HideCursor(void);
extern void  ShowCursor(void);
extern Handle GetResource(long type, short id);
extern void  HLock(Handle h);
extern void  ReleaseResource(Handle h);
extern void  SetRect(Rect *r, short l, short t, short rr, short b);
extern void  InvertRect(const Rect *r);
extern void  EraseRect(const Rect *r);
extern void  FrameRect(const Rect *r);
extern void  InsetRect(Rect *r, short dh, short dv);
extern void  MoveTo(short h, short v);
extern void  DrawString(ConstStr255Param s);
extern short StringWidth(ConstStr255Param s);
extern void  TextFont(short f);
extern void  TextSize(short s);
extern void  TextFace(short f);
#endif
