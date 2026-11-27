#!/usr/bin/env python3
"""Host check for the PS5 port's tile blending (ps5/ps5main.c, tinted_blend).

tinted_blend replaces the plain per-pixel blend Brogue's tiles were first drawn
with; it must give the same bytes.  This compiles it next to that reference and
compares both on random textures, tints, alpha, clipping and scaling.
Prints PASS or FAIL; exits non-zero on a difference."""
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
source = (ROOT / "ps5" / "ps5main.c").read_text()
match = re.search(r"/\* BEGIN tinted_blend.*?\*/\n(.*?)/\* END tinted_blend \*/", source, re.S)
if not match:
    sys.exit("FAIL: tinted_blend markers not found in ps5/ps5main.c")

program = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t Uint8;
typedef uint32_t Uint32;
typedef struct { int x, y, w, h; } SDL_Rect;
""" + match.group(1) + r"""
/* The original per-pixel blend, as first written in ps5main.c. */
static void reference(Uint8 *to_pixels, int to_pitch, int to_w, int to_h,
                      const Uint8 *from_pixels, int from_pitch, int from_w,
                      int from_h, Uint8 tr, Uint8 tg, Uint8 tb,
                      SDL_Rect s, SDL_Rect d)
{
    int x, y;
    for (y = 0; y < d.h; y++) {
        int dy = d.y + y, sy = s.y + y * s.h / d.h;
        const Uint32 *from;
        Uint8 *to;
        if (dy < 0 || dy >= to_h || sy < 0 || sy >= from_h)
            continue;
        from = (const Uint32 *) (from_pixels + sy * from_pitch);
        to = to_pixels + dy * to_pitch;
        for (x = 0; x < d.w; x++) {
            int dx = d.x + x, sx = s.x + x * s.w / d.w;
            Uint32 p;
            unsigned a;
            Uint8 *o;
            if (dx < 0 || dx >= to_w || sx < 0 || sx >= from_w)
                continue;
            p = from[sx];
            a = p >> 24;
            if (!a)
                continue;
            o = to + dx * 4;
            o[0] = (Uint8) (o[0] + ((int) (((p >> 16) & 255) * tr / 255) - o[0]) * (int) a / 255);
            o[1] = (Uint8) (o[1] + ((int) (((p >> 8) & 255) * tg / 255) - o[1]) * (int) a / 255);
            o[2] = (Uint8) (o[2] + ((int) ((p & 255) * tb / 255) - o[2]) * (int) a / 255);
            o[3] = 255;
        }
    }
}

static unsigned seed = 12345;
static unsigned rnd(unsigned n) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % n; }

int main(void)
{
    enum { TW = 64, TH = 48, GW = 80, GH = 60 };
    static Uint32 tex[TH][TW];
    static Uint8 a[GH][GW * 4], b[GH][GW * 4];
    long cases = 0;
    for (int round = 0; round < 20000; round++) {
        for (int y = 0; y < TH; y++)
            for (int x = 0; x < TW; x++) {
                unsigned alpha = rnd(4) == 0 ? 0 : rnd(4) == 0 ? 255 : rnd(256);
                tex[y][x] = alpha << 24 | rnd(1u << 24);
            }
        for (int y = 0; y < GH; y++)
            for (int x = 0; x < GW * 4; x++)
                a[y][x] = b[y][x] = (Uint8) rnd(256);
        SDL_Rect s = { (int) rnd(TW + 8) - 4, (int) rnd(TH + 8) - 4, 1 + (int) rnd(TW), 1 + (int) rnd(TH) };
        SDL_Rect d;
        d.w = rnd(2) ? s.w : 1 + (int) rnd(GW);   /* half unscaled, as Brogue's tiles */
        d.h = rnd(2) ? s.h : 1 + (int) rnd(GH);
        d.x = (int) rnd(GW + 40) - 20;
        d.y = (int) rnd(GH + 40) - 20;
        Uint8 tr = rnd(256), tg = rnd(256), tb = rnd(256);
        reference(&a[0][0], GW * 4, GW, GH, (Uint8 *) tex, TW * 4, TW, TH, tr, tg, tb, s, d);
        tinted_blend(&b[0][0], GW * 4, GW, GH, (Uint8 *) tex, TW * 4, TW, TH, tr, tg, tb, s, d);
        if (memcmp(a, b, sizeof a)) {
            printf("FAIL: round %d differs (s %d,%d %dx%d d %d,%d %dx%d)\n",
                   round, s.x, s.y, s.w, s.h, d.x, d.y, d.w, d.h);
            return 1;
        }
        cases++;
    }
    printf("PASS: %ld random blends identical to the reference\n", cases);
    return 0;
}
"""

with tempfile.TemporaryDirectory() as work:
    c_file = pathlib.Path(work) / "blend.c"
    exe = pathlib.Path(work) / "blend"
    c_file.write_text(program)
    built = subprocess.run(["cc", "-O2", "-std=c99", "-Wall", "-fsanitize=address,undefined",
                            "-o", str(exe), str(c_file)], capture_output=True, text=True)
    if built.returncode:
        sys.exit("FAIL: does not compile\n" + built.stderr)
    run = subprocess.run([str(exe)], capture_output=True, text=True)
    print(run.stdout.strip() or run.stderr.strip())
    sys.exit(run.returncode)
