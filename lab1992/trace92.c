#include <windows.h>

/* TRACE92.EXE - Integer Fixed-Point Whitted Raytracer (Chrome Spheres!) */
#define W          160
#define H          120
#define NUM_SPH    3
#define MAX_DEPTH  3

typedef struct {
    int x, y, z;
} Vec3;

typedef struct {
    Vec3 center;
    int r;
    int cr, cg, cb;   /* base RGB 0..255 */
    int refl;         /* 0..256 reflectivity */
} Sphere;

static unsigned char g_bits[W * H];
static int g_scanY = H - 1;
static int g_viewIdx = 0;
static int g_rendering = 1;

static Sphere g_sph[NUM_SPH];

/* 16-color palette (B, G, R, 0) tuned for chrome, gold, ruby & sky */
static struct {
    BITMAPINFOHEADER bmiHeader;
    RGBQUAD bmiColors[16];
} g_bmi = {
    { sizeof(BITMAPINFOHEADER), W, H, 1, 8, BI_RGB, 0, 0, 0, 16, 16 },
    {
        {  10,   8,   8, 0 }, /* 0: black */
        {  44,  40,  40, 0 }, /* 1: dark slate */
        { 112, 112, 116, 0 }, /* 2: mid gray */
        { 186, 190, 194, 0 }, /* 3: silver */
        { 250, 252, 252, 0 }, /* 4: white highlight */
        {  96,  40,  16, 0 }, /* 5: deep navy sky */
        { 182,  98,  34, 0 }, /* 6: azure sky */
        { 232, 200, 152, 0 }, /* 7: horizon cyan */
        {  26,  20, 118, 0 }, /* 8: dark ruby */
        {  58,  66, 228, 0 }, /* 9: bright ruby */
        {  18,  56, 104, 0 }, /* 10: dark bronze */
        {  48, 176, 240, 0 }, /* 11: bright gold */
        {  76,  72,  26, 0 }, /* 12: dark teal checker */
        {  30,  34,  68, 0 }, /* 13: warm shadow */
        { 102, 228, 252, 0 }, /* 14: sun amber */
        { 238, 168, 116, 0 }  /* 15: cool chrome blue */
    }
};

static unsigned char g_bayer4[4][4] = {
    {  0,  8,  2, 10 },
    { 12,  4, 14,  6 },
    {  3, 11,  1,  9 },
    { 15,  7, 13,  5 }
};

static void setup_scene(int idx) {
    if (idx == 0) {
        /* Hero chrome center + gold left + ruby right */
        g_sph[0].center.x = 0;    g_sph[0].center.y = 175; g_sph[0].center.z = 560;
        g_sph[0].r = 175; g_sph[0].cr = 210; g_sph[0].cg = 225; g_sph[0].cb = 240; g_sph[0].refl = 215;

        g_sph[1].center.x = -265; g_sph[1].center.y = 105; g_sph[1].center.z = 470;
        g_sph[1].r = 105; g_sph[1].cr = 240; g_sph[1].cg = 185; g_sph[1].cb = 65;  g_sph[1].refl = 175;

        g_sph[2].center.x = 245;  g_sph[2].center.y = 95;  g_sph[2].center.z = 440;
        g_sph[2].r = 95;  g_sph[2].cr = 225; g_sph[2].cg = 65;  g_sph[2].cb = 65;  g_sph[2].refl = 140;
    } else {
        /* Pyramid triad view */
        g_sph[0].center.x = -110; g_sph[0].center.y = 150; g_sph[0].center.z = 540;
        g_sph[0].r = 150; g_sph[0].cr = 220; g_sph[0].cg = 232; g_sph[0].cb = 245; g_sph[0].refl = 225;

        g_sph[1].center.x = 180;  g_sph[1].center.y = 135; g_sph[1].center.z = 500;
        g_sph[1].r = 135; g_sph[1].cr = 245; g_sph[1].cg = 190; g_sph[1].cb = 70;  g_sph[1].refl = 190;

        g_sph[2].center.x = 20;   g_sph[2].center.y = 75;  g_sph[2].center.z = 360;
        g_sph[2].r = 75;  g_sph[2].cr = 235; g_sph[2].cg = 68;  g_sph[2].cb = 72;  g_sph[2].refl = 155;
    }
}

static int isqrt_l(unsigned long n) {
    unsigned long bit, res;
    res = 0L;
    bit = ((unsigned long)1L) << 30;
    while (bit > n) bit >>= 2;
    while (bit != 0L) {
        if (n >= res + bit) {
            n -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (int)res;
}

static void vec_norm(Vec3 *v) {
    long len2;
    int len;
    len2 = (long)v->x * (long)v->x + (long)v->y * (long)v->y + (long)v->z * (long)v->z;
    if (len2 <= 0L) {
        v->x = 0; v->y = 256; v->z = 0;
        return;
    }
    len = isqrt_l((unsigned long)len2);
    if (len < 1) len = 1;
    v->x = (int)(((long)v->x * 256L) / len);
    v->y = (int)(((long)v->y * 256L) / len);
    v->z = (int)(((long)v->z * 256L) / len);
}

static int dot_v(Vec3 a, Vec3 b) {
    long s;
    s = (long)a.x * (long)b.x + (long)a.y * (long)b.y + (long)a.z * (long)b.z;
    return (int)(s >> 8);
}

/* Ray-sphere intersection using scaled 32-bit math to avoid overflow */
static int hit_sphere(Vec3 ro, Vec3 rd, int si, int maxT) {
    long ocx, ocy, ocz;
    long a, b, c, disc;
    int sq, t;
    ocx = (long)(ro.x - g_sph[si].center.x);
    ocy = (long)(ro.y - g_sph[si].center.y);
    ocz = (long)(ro.z - g_sph[si].center.z);
    if (ocx > 2500L || ocx < -2500L || ocy > 2500L || ocy < -2500L || ocz > 2500L || ocz < -2500L) {
        return -1;
    }
    a = ((long)rd.x * rd.x + (long)rd.y * rd.y + (long)rd.z * rd.z) >> 8;
    b = (ocx * rd.x + ocy * rd.y + ocz * rd.z) >> 8;
    c = (ocx * ocx + ocy * ocy + ocz * ocz - (long)g_sph[si].r * g_sph[si].r) >> 8;
    disc = b * b - a * c;
    if (disc < 0L || a <= 0L) return -1;
    sq = isqrt_l((unsigned long)disc);
    t = (int)(((-b - sq) * 256L) / a);
    if (t > 4 && t < maxT) return t;
    t = (int)(((-b + sq) * 256L) / a);
    if (t > 4 && t < maxT) return t;
    return -1;
}

static int in_shadow(Vec3 p, Vec3 ldir) {
    int i;
    for (i = 0; i < NUM_SPH; i++) {
        if (hit_sphere(p, ldir, i, 2400) > 0) return 1;
    }
    return 0;
}

static void sky_color(Vec3 rd, int *r, int *g, int *b) {
    int t, sun;
    Vec3 sunDir;
    sunDir.x = -148; sunDir.y = 178; sunDir.z = -108;
    vec_norm(&sunDir);
    t = rd.y;
    if (t < 0) t = 0;
    if (t > 256) t = 256;
    *r = 160 - (int)(((long)t * 130L) >> 8);
    *g = 205 - (int)(((long)t * 125L) >> 8);
    *b = 242 - (int)(((long)t * 110L) >> 8);
    sun = dot_v(rd, sunDir);
    if (sun > 240) {
        *r = 255; *g = 250; *b = 220;
    } else if (sun > 224) {
        *r = (*r + 255) / 2;
        *g = (*g + 235) / 2;
        *b = (*b + 160) / 2;
    }
}

static unsigned char nearest_dither(int r, int g, int b, int x, int y) {
    int i, d, dr, dg, db;
    long bestD, dist;
    int bestI;
    d = ((int)g_bayer4[y & 3][x & 3] - 8) * 3;
    r += d; g += d; b += d;
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g < 0) g = 0; if (g > 255) g = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
    bestD = 0x7FFFFFFFL;
    bestI = 0;
    for (i = 0; i < 16; i++) {
        dr = r - (int)g_bmi.bmiColors[i].rgbRed;
        dg = g - (int)g_bmi.bmiColors[i].rgbGreen;
        db = b - (int)g_bmi.bmiColors[i].rgbBlue;
        dist = (long)dr * dr + (long)dg * dg + (long)db * db;
        if (dist < bestD) {
            bestD = dist;
            bestI = i;
        }
    }
    return (unsigned char)bestI;
}

static unsigned char trace_pixel(int px, int py) {
    Vec3 ro, rd, hp, n, ldir, reflD;
    Vec3 jitter[4];
    int depth, bestT, hitIdx, isFloor, i, t;
    int accR, accG, accB, weight;
    int locR, locG, locB, reflW;
    int diff, spec, shad, s;
    int cx, cz, check;
    int ndl, hdot;
    Vec3 hv;

    ro.x = g_viewIdx ? -40 : 0;
    ro.y = g_viewIdx ? 210 : 195;
    ro.z = -120;

    /* Primary ray: bottom-up py=0 is bottom */
    rd.x = (int)(((long)(px - W / 2) * 320L) / W);
    rd.y = (int)(((long)(py - H / 2) * 240L) / H);
    rd.z = 256;
    vec_norm(&rd);

    ldir.x = -148; ldir.y = 178; ldir.z = -108;
    vec_norm(&ldir);

    /* 4-sample soft shadow offsets around key light */
    jitter[0].x = ldir.x - 16; jitter[0].y = ldir.y + 8;  jitter[0].z = ldir.z;
    jitter[1].x = ldir.x + 16; jitter[1].y = ldir.y + 8;  jitter[1].z = ldir.z;
    jitter[2].x = ldir.x;      jitter[2].y = ldir.y - 12; jitter[2].z = ldir.z + 14;
    jitter[3].x = ldir.x;      jitter[3].y = ldir.y + 12; jitter[3].z = ldir.z - 14;
    for (s = 0; s < 4; s++) vec_norm(&jitter[s]);

    accR = 0; accG = 0; accB = 0;
    weight = 256;

    for (depth = 0; depth < MAX_DEPTH; depth++) {
        bestT = 3200;
        hitIdx = -1;
        isFloor = 0;

        for (i = 0; i < NUM_SPH; i++) {
            t = hit_sphere(ro, rd, i, bestT);
            if (t > 0) {
                bestT = t;
                hitIdx = i;
            }
        }

        /* Infinite checkerboard plane at y = 0 */
        if (rd.y < -2) {
            t = (int)(((long)(-ro.y) * 256L) / rd.y);
            if (t > 4 && t < bestT) {
                bestT = t;
                hitIdx = -1;
                isFloor = 1;
            }
        }

        if (hitIdx < 0 && !isFloor) {
            sky_color(rd, &locR, &locG, &locB);
            accR += (int)(((long)locR * weight) >> 8);
            accG += (int)(((long)locG * weight) >> 8);
            accB += (int)(((long)locB * weight) >> 8);
            break;
        }

        hp.x = ro.x + (int)(((long)rd.x * bestT) >> 8);
        hp.y = ro.y + (int)(((long)rd.y * bestT) >> 8);
        hp.z = ro.z + (int)(((long)rd.z * bestT) >> 8);

        if (isFloor) {
            int fog;
            n.x = 0; n.y = 256; n.z = 0;
            hp.y = 2; /* bias above plane */
            cx = (hp.x + 8192) >> 7;
            cz = (hp.z + 8192) >> 7;
            check = (cx ^ cz) & 1;

            /* 4-sample soft shadow check */
            shad = 0;
            for (s = 0; s < 4; s++) {
                if (in_shadow(hp, jitter[s])) shad++;
            }
            diff = 220 - shad * 38;
            if (check) {
                locR = (int)(((long)210 * diff) >> 8);
                locG = (int)(((long)205 * diff) >> 8);
                locB = (int)(((long)195 * diff) >> 8);
            } else {
                locR = (int)(((long)48 * diff) >> 8);
                locG = (int)(((long)68 * diff) >> 8);
                locB = (int)(((long)74 * diff) >> 8);
            }
            /* Distance fog toward horizon cyan */
            fog = (bestT - 900) / 8;
            if (fog < 0) fog = 0;
            if (fog > 220) fog = 220;
            locR = locR + (int)(((long)(160 - locR) * fog) >> 8);
            locG = locG + (int)(((long)(205 - locG) * fog) >> 8);
            locB = locB + (int)(((long)(240 - locB) * fog) >> 8);
            reflW = (bestT < 1600) ? 72 : 0;
        } else {
            n.x = hp.x - g_sph[hitIdx].center.x;
            n.y = hp.y - g_sph[hitIdx].center.y;
            n.z = hp.z - g_sph[hitIdx].center.z;
            vec_norm(&n);
            hp.x += n.x >> 5;
            hp.y += n.y >> 5;
            hp.z += n.z >> 5;

            ndl = dot_v(n, ldir);
            if (ndl < 0) ndl = 0;
            shad = in_shadow(hp, ldir) ? 1 : 0;
            diff = 56 + (shad ? 0 : (int)(((long)ndl * 195L) >> 8));

            /* Blinn-Phong specular highlight */
            hv.x = ldir.x - rd.x;
            hv.y = ldir.y - rd.y;
            hv.z = ldir.z - rd.z;
            vec_norm(&hv);
            hdot = dot_v(n, hv);
            spec = 0;
            if (!shad && hdot > 180) {
                int sp;
                sp = hdot - 180;
                spec = (sp * sp) / 22;
                if (spec > 220) spec = 220;
            }
            locR = (int)(((long)g_sph[hitIdx].cr * diff) >> 8) + spec;
            locG = (int)(((long)g_sph[hitIdx].cg * diff) >> 8) + spec;
            locB = (int)(((long)g_sph[hitIdx].cb * diff) >> 8) + spec;
            if (locR > 255) locR = 255;
            if (locG > 255) locG = 255;
            if (locB > 255) locB = 255;
            reflW = g_sph[hitIdx].refl;
        }

        {
            int ownW;
            ownW = (int)(((long)weight * (256 - reflW)) >> 8);
            accR += (int)(((long)locR * ownW) >> 8);
            accG += (int)(((long)locG * ownW) >> 8);
            accB += (int)(((long)locB * ownW) >> 8);
            weight = (int)(((long)weight * reflW) >> 8);
        }

        if (weight < 18) break;

        /* Reflect ray: r = d - 2 * dot(d, n) * n */
        ndl = dot_v(rd, n);
        reflD.x = rd.x - (int)(((long)2 * ndl * n.x) >> 8);
        reflD.y = rd.y - (int)(((long)2 * ndl * n.y) >> 8);
        reflD.z = rd.z - (int)(((long)2 * ndl * n.z) >> 8);
        vec_norm(&reflD);
        ro = hp;
        rd = reflD;
    }

    return nearest_dither(accR, accG, accB, px, py);
}

static void start_render(HWND hWnd) {
    int i;
    for (i = 0; i < W * H; i++) g_bits[i] = 5;
    setup_scene(g_viewIdx);
    g_scanY = H - 1;
    g_rendering = 1;
    InvalidateRect(hWnd, NULL, FALSE);
    SetTimer(hWnd, 1, 20, NULL);
}

long FAR PASCAL _export WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    HDC hdc;
    PAINTSTRUCT ps;
    RECT rc;
    int x, rows;
    char hud[48];
    switch (msg) {
    case WM_CREATE:
        start_render(hWnd);
        return 0;
    case WM_TIMER:
        if (g_rendering) {
            for (rows = 0; rows < 3 && g_scanY >= 0; rows++) {
                for (x = 0; x < W; x++) {
                    g_bits[g_scanY * W + x] = trace_pixel(x, g_scanY);
                }
                g_scanY--;
            }
            if (g_scanY < 0) {
                g_rendering = 0;
                KillTimer(hWnd, 1);
            }
            InvalidateRect(hWnd, NULL, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
    case WM_KEYDOWN:
        g_viewIdx = !g_viewIdx;
        start_render(hWnd);
        return 0;
    case WM_PAINT:
        hdc = BeginPaint(hWnd, &ps);
        GetClientRect(hWnd, &rc);
        StretchDIBits(hdc, 0, 0, rc.right, rc.bottom, 0, 0, W, H,
                      g_bits, (LPBITMAPINFO)&g_bmi, DIB_RGB_COLORS, SRCCOPY);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(255, 255, 0));
        if (g_rendering) {
            wsprintf(hud, "TRACE92 Whitted %d/%d", H - 1 - g_scanY, H);
        } else {
            wsprintf(hud, "TRACE92 Done (Click:View %d)", g_viewIdx + 1);
        }
        TextOut(hdc, 6, 4, hud, lstrlen(hud));
        EndPaint(hWnd, &ps);
        return 0;
    case WM_DESTROY:
        KillTimer(hWnd, 1);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProc(hWnd, msg, wParam, lParam);
}

int PASCAL WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmd, int nShow) {
    WNDCLASS wc;
    HWND hWnd;
    MSG msg;
    (void)hPrev;
    (void)lpCmd;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = hInst;
    wc.hIcon = LoadIcon(NULL, IDI_APPLICATION);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszMenuName = NULL;
    wc.lpszClassName = "Trace92Class";
    RegisterClass(&wc);
    hWnd = CreateWindow("Trace92Class", "TRACE92 Fixed-Point Raytracer",
        WS_OVERLAPPEDWINDOW, 60, 260, 340, 275, NULL, NULL, hInst, NULL);
    ShowWindow(hWnd, nShow);
    UpdateWindow(hWnd);
    while (GetMessage(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
    }
    return msg.wParam;
}
