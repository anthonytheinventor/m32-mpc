// The screen saver for the M32's 128x32 screen: flying through stars. Each pixel is lit at some time
// and none stays lit; test_helper.c checks it.
#ifndef M32SAVER_H
#define M32SAVER_H

#include <stdlib.h>

#include "m32screen.h"

#define SAVER_FRAME_MS 90   /* the screen takes 80 ms for a full picture */

// The same number for the same n, spread over 0 to 32767.
static int scatter(unsigned n) {
    n = (n ^ 61) ^ (n >> 16);
    n *= 9;
    n ^= n >> 4;
    n *= 0x27d4eb2d;
    return (int)((n ^ (n >> 15)) & 0x7FFF);
}

static void draw_line(unsigned char *picture, int x0, int y0, int x1, int y1) {
    int steps = abs(x1 - x0) > abs(y1 - y0) ? abs(x1 - x0) : abs(y1 - y0);
    if (steps == 0) steps = 1;
    if (steps > 1000) return;
    for (int i = 0; i <= steps; i++)
        set_pixel(picture, x0 + (x1 - x0) * i / steps, y0 + (y1 - y0) * i / steps);
}

static void draw_saver(unsigned char *picture, unsigned frame) {
    memset(picture, 0, SCREEN_BYTES);
    for (unsigned star = 0; star < 70; star++) {
        unsigned age = frame * 3 + (unsigned)scatter(star * 7) % 256, life = age / 256;
        int depth = 260 - (int)(age % 256);
        int sx = scatter(star * 131 + life * 977) % 512 - 256, sy = scatter(star * 57 + life * 353 + 9) % 256 - 128;
        int x = 64 + sx * 32 / depth, y = 16 + sy * 32 / depth;
        set_pixel(picture, x, y);
        if (depth < 110) draw_line(picture, x, y, 64 + sx * 32 / (depth + 9), 16 + sy * 32 / (depth + 9));
    }
}

#endif
