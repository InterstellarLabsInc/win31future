#ifndef PNG92_H
#define PNG92_H

/*
 * png92.h - Reusable zero-DGROUP far-memory PNG decoder for 16-bit
 *           Windows 3.1 (MSC 6.0 -AM) and host ANSI C89 testing.
 *
 * Supports RFC 1950/1951 zlib/DEFLATE (stored, fixed Huffman, dynamic
 * Huffman, 32 KB sliding window), scanline filters 0..4, color types
 * 0/2/3/4/6, PLTE + tRNS compositing over white, outputting a single
 * GlobalAlloc bottom-up 8bpp Windows DIB (BITMAPINFOHEADER + 256 RGBQUAD
 * + DWORD-aligned scanlines).
 */

#include "html5_92.h"

#define PNG92_MAX_W        512U
#define PNG92_MAX_H        256U
#define PNG92_MAX_FILE     32768UL
#define PNG92_MAX_DIB_DATA 60000UL
#define PNG92_MAX_ACCENTS  24U

#define PNG92_HDR_BYTES    (40UL + 256UL * 4UL)

typedef struct {
    HGLOBAL h_dib;         /* BITMAPINFOHEADER + 256 RGBQUAD + bottom-up 8bpp bits */
    unsigned int width;
    unsigned int height;
    unsigned int stride;
    unsigned int pal_used;
    unsigned char color_type;
    unsigned char bit_depth;
    unsigned char accent_rgb[PNG92_MAX_ACCENTS][3];
    unsigned int accent_count;
} PNG92_IMG;

int  png92_decode(const unsigned char H5_FAR *png_data,
                  unsigned long png_len,
                  PNG92_IMG H5_FAR *out_img);
void png92_free(PNG92_IMG H5_FAR *img);

#endif
