// SPDX-License-Identifier: GPL-2.0-only
// Host test: cc -O2 test-yuv.c -lm -o /tmp/test-yuv && /tmp/test-yuv
#include <assert.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

typedef uint8_t u8;
static bool scene;
#define max(a,b) ((a) > (b) ? (a) : (b))
#define min(a,b) ((a) < (b) ? (a) : (b))
#define int_sqrt(n) ((unsigned long)sqrt(n))
#include "yuyv.h"

enum { W = 1280, N = W * 720 };
static u8 raw[N * 5 / 4], packed[N * 2], planar[N * 3 / 2];

int main(void)
{
	uint32_t state = 7;

	for (size_t i = 0; i < sizeof(raw); ++i) {
		state = state * 1664525u + 1013904223u;
		raw[i] = state >> 24;
	}
	for (int mode = 0; mode < 4; ++mode) {
		scene = mode & 1;
		init_curve();
		make_yuv(packed, raw, mode & 2, false);
		make_yuv(planar, raw, mode & 2, true);
		for (int i = 0; i < N; ++i) {
			assert(planar[i] == packed[2 * i]);
			assert(planar[N + i / W / 2 * W + i % W] == packed[2 * i + 1]);
		}
	}
	puts("Both Bayer orders and both tone curves match.");
}
