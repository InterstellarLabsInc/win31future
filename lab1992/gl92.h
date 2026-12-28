#ifndef GL92_H
#define GL92_H

/*
 * gl92.h - Reusable 16-bit Windows 3.1 software OpenGL 1.0-subset DLL
 *
 * Renders Gouraud-shaded, Z-buffered primitives into a 256-color DIB
 * with a 6x6x6 RGB palette + 4x4 Bayer ordered dithering.
 * Pure ANSI C89 / Microsoft C 6.0 (-c -G2sw -W2 -AM -Oas -Zp).
 */

#define GL92_POINTS           0
#define GL92_LINES            1
#define GL92_TRIANGLES        2
#define GL92_QUADS            3

#define GL92_COLOR_BUFFER_BIT 1
#define GL92_DEPTH_BUFFER_BIT 2

#define GL92_STAT_WIDTH       0
#define GL92_STAT_HEIGHT      1
#define GL92_STAT_TRIS        2
#define GL92_STAT_PIXELS      3

#ifdef GL92_BUILD_DLL
#define GL92_API FAR PASCAL _export
typedef DWORD GL92_F;
#else
#define GL92_API FAR PASCAL
typedef float GL92_F;
#endif

void GL92_API gl92ClearColor(GL92_F r, GL92_F g, GL92_F b);
void GL92_API gl92Clear(int mask);
void GL92_API gl92LoadIdentity(void);
void GL92_API gl92Translatef(GL92_F x, GL92_F y, GL92_F z);
void GL92_API gl92Rotatef(GL92_F angle, GL92_F x, GL92_F y, GL92_F z);
void GL92_API gl92Scalef(GL92_F x, GL92_F y, GL92_F z);
void GL92_API gl92Begin(int mode);
void GL92_API gl92End(void);
void GL92_API gl92Vertex3f(GL92_F x, GL92_F y, GL92_F z);
void GL92_API gl92Color3f(GL92_F r, GL92_F g, GL92_F b);
void GL92_API gl92SetSize(int width, int height);
void GL92_API gl92Flush(HDC hdc, int dst_x, int dst_y, int dst_w, int dst_h);
int  GL92_API gl92GetStats(int which);

#endif
