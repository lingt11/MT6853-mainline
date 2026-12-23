#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Check the OV8856 fixed pad contract without opening any device."""
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent
SOURCE = (ROOT / "cannon-ov8856-ofilm.c").read_text()
START = SOURCE.index("static int ofilm_enum_code(")
END = SOURCE.index("static const struct v4l2_subdev_video_ops", START)
CODE = re.search(r"^#define OFILM_CODE +\w+$", SOURCE, re.M).group()

MOCK = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <time.h>
#include <linux/v4l2-subdev.h>
#include "mode.h"

struct v4l2_subdev { int unused; };
struct v4l2_subdev_state { int unchanged; };
struct v4l2_subdev_client_info;
struct mock_csi2 {
	unsigned int num_data_lanes, clock_lane, data_lanes[2];
};
struct v4l2_mbus_config {
	unsigned int type;
	union { struct mock_csi2 mipi_csi2; } bus;
};
enum { V4L2_MBUS_CSI2_DPHY = 1 };
struct ofilm { struct v4l2_subdev sd; struct mock_csi2 csi2; };
#define to_ofilm(sd) ((struct ofilm *)(sd))
'''

TEST = r'''
static void verify_format(const struct v4l2_mbus_framefmt *f)
{
	assert(f->width == 1632 && f->height == 1224);
	assert(f->code == MEDIA_BUS_FMT_SBGGR10_1X10);
	assert(f->field == V4L2_FIELD_NONE && f->colorspace == V4L2_COLORSPACE_RAW);
}

int main(void)
{
	struct ofilm s = { .csi2 = { 2, 0, { 1, 2 } } };
	struct v4l2_subdev_state states[] = { { 17 }, { 23 } };
	const unsigned int wh[] = {
		V4L2_SUBDEV_FORMAT_TRY, V4L2_SUBDEV_FORMAT_ACTIVE,
	};
	const unsigned int raw = MEDIA_BUS_FMT_SBGGR10_1X10;

	for (unsigned int i = 0; i < 2; ++i) {
		struct v4l2_subdev_state *st = &states[i];
		struct v4l2_subdev_format f = {
			.which = wh[i], .format = { .width = 5, .height = 9, .code = 1 },
		};
		struct v4l2_subdev_mbus_code_enum c = { .which = wh[i], .code = 1 };
		struct v4l2_subdev_frame_size_enum z = { .which = wh[i], .code = raw };

		assert(ofilm_enum_code(&s.sd, st, &c) == 0 && c.code == raw);
		assert(ofilm_enum_size(&s.sd, st, &z) == 0);
		assert(z.min_width == 1632 && z.max_width == 1632);
		assert(z.min_height == 1224 && z.max_height == 1224);
		assert(ofilm_set_fmt(&s.sd, NULL, st, &f) == 0);
		verify_format(&f.format);
		f.format.width = 2;
		assert(ofilm_get_fmt(&s.sd, st, &f) == 0);
		verify_format(&f.format);
		f.pad = 1;
		f.format.width = 3;
		assert(ofilm_get_fmt(&s.sd, st, &f) == -EINVAL && f.format.width == 3);
		assert(ofilm_set_fmt(&s.sd, NULL, st, &f) == -EINVAL && f.format.width == 3);
		assert(f.which == wh[i]);

		for (unsigned int bad = 0; bad < 3; ++bad) {
			c.pad = z.pad = bad == 0;
			c.index = z.index = bad == 1;
			c.code = 123;
			z.code = bad == 2 ? 1 : raw;
			z.min_width = 31;
			z.max_height = 43;
			if (bad < 2)
				assert(ofilm_enum_code(&s.sd, st, &c) == -EINVAL && c.code == 123);
			assert(ofilm_enum_size(&s.sd, st, &z) == -EINVAL);
			assert(z.min_width == 31 && z.max_height == 43);
		}
	}
	assert(states[0].unchanged == 17 && states[1].unchanged == 23);
	struct v4l2_mbus_config bus = { .type = 123 };
	assert(ofilm_get_bus(&s.sd, 1, &bus) == -EINVAL && bus.type == 123);
	assert(ofilm_get_bus(&s.sd, 0, &bus) == 0 && bus.type == V4L2_MBUS_CSI2_DPHY);
	assert(bus.bus.mipi_csi2.num_data_lanes == 2);
	assert(bus.bus.mipi_csi2.clock_lane == 0);
	assert(bus.bus.mipi_csi2.data_lanes[0] == 1 && bus.bus.mipi_csi2.data_lanes[1] == 2);
	return 0;
}
'''

with tempfile.TemporaryDirectory(prefix="ov8856-pad-") as tmp:
    src = Path(tmp) / "test.c"
    binary = Path(tmp) / "test"
    src.write_text("\n".join((MOCK, CODE, SOURCE[START:END], TEST)))
    cc = shlex.split(os.environ.get("CC", "cc"))
    cflags = shlex.split(os.environ.get("CFLAGS", ""))
    subprocess.run(
        cc + ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
              "-I", str(ROOT), str(src), "-o", str(binary)] + cflags,
        check=True,
    )
    subprocess.run([str(binary)], check=True)
print("PASS: OV8856 fixed TRY/ACTIVE format, invalid pad/index/code and CSI-2 copy")
