#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the driver's real power and streaming functions with injected host-side ops."""
from pathlib import Path
import os
import shlex
import subprocess
import tempfile

DRIVER = Path(__file__).with_name("cannon-ov8856-ofilm.c")
SOURCE = DRIVER.read_text()
START = SOURCE.index("static int ofilm_power_off(")
END = SOURCE.index("static int ofilm_enum_code(", START)

MOCK = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define BIT(i) (1UL << (i))
#include "mode.h"
typedef unsigned char u8;
typedef uint16_t u16;
#define OFILM_CHIP_ID_HIGH 0x300b
#define OFILM_MODE_SELECT 0x0100
struct clk { int on, lock; unsigned long rate; };
struct gpio_desc { int value; };
struct regulator { int index, on, uv; };
struct device_node { int index; };
struct device { struct device_node *of_node; };
struct media_pipeline { int index; };
struct media_entity_ops { bool get_fwnode_pad; };
struct media_entity {
	bool is_subdev;
	struct v4l2_subdev *sd;
	struct media_entity_ops *ops;
};
struct v4l2_subdev { struct device *dev; };
struct media_pad {
	struct media_pipeline *pipeline;
	struct media_pad *remote;
	struct media_entity *entity;
	unsigned long flags;
	int index;
};
struct mock_client { struct device dev; unsigned int addr; };
struct mock_ctrl { int val; struct { int val; } cur; };
struct ofilm {
    struct mock_ctrl *exposure, *gain;
    struct v4l2_subdev sd;
    struct mock_client *client;
    struct { unsigned int num_data_lanes; } csi2;
    int lock;
    bool streaming, removing, suspended, bars;
	struct media_pad pad;
	struct device_node *peer, *peer_parent;
	struct regulator *rails[3];
	struct clk *xclk;
	struct gpio_desc *reset;
	unsigned long rail_mask;
	bool clock_on, rate_locked, reset_owned;
};
static const struct { const char *name; int uv; } supplies[] = {
	{ "dovdd", 1800000 }, { "avdd", 2804000 }, { "dvdd", 1200000 }
};
static struct clk clock;
static struct gpio_desc reset;
static struct regulator rails[3];
static unsigned int calls, fail_on, reset_error;
static int busy_rail, disable_steps;
static bool mismatch;
static struct mock_client client;
static struct mock_ctrl exposure, gain;
enum { STANDBY_WRITES = 241, CONTROL_WRITES = 5,
       START_WRITES = STANDBY_WRITES + CONTROL_WRITES + 1 };
static const unsigned short control_addrs[CONTROL_WRITES] =
    { 0x3500, 0x3501, 0x3502, 0x3508, 0x3509 };
static const unsigned char control_values[CONTROL_WRITES] =
    { OFILM_EXP_DEFAULT >> 12, (OFILM_EXP_DEFAULT >> 4) & 255,
      (OFILM_EXP_DEFAULT & 15) << 4, OFILM_GAIN_DEFAULT >> 8,
      OFILM_GAIN_DEFAULT & 255 };
static unsigned int reads, write_attempts, table_writes, starts, stops;
static unsigned int write_fail, read_fail, chip_id, mode_select, orient_fail;
static unsigned int diagnostic_calls, warnings, errors;
static int standby_error;
#define to_ofilm(s) ((struct ofilm *)((char *)(s) - offsetof(struct ofilm, sd)))
#define dev_err(dev, ...) ((void)(dev), errors++, diagnostic_calls++)
#define dev_warn(dev, ...) ((void)(dev), warnings++, diagnostic_calls++)
static void mutex_lock(int *lock) { assert(!*lock); *lock = 1; }
static void mutex_unlock(int *lock) { assert(*lock); *lock = 0; }

static int ofilm_read(struct ofilm *s, u16 addr, u8 *data, u16 len)
{
    assert(s->lock && s->clock_on && !s->streaming && !reset.value);
    reads++;
    if (reads == 1) {
        assert(addr == OFILM_CHIP_ID_HIGH && len == 2);
        data[0] = chip_id >> 8;
        data[1] = chip_id;
    } else {
        assert(reads == 2 && addr == OFILM_MODE_SELECT && len == 1);
        data[0] = mode_select;
    }
    return reads == read_fail ? -EIO : 0;
}

static int ofilm_write(void *ctx, unsigned short addr, unsigned char value)
{
    struct ofilm *s = ctx;
    assert(s->lock && s->clock_on && !reset.value);
    if (s->streaming && addr == OFILM_MODE_SELECT && !value && standby_error)
        return standby_error;
    if (++write_attempts == write_fail)
        return -EIO;
    if (addr == OFILM_MODE_SELECT && value == 1)
        starts++;
    else if (s->streaming && addr == OFILM_MODE_SELECT && !value)
        stops++;
    else {
        if (table_writes >= STANDBY_WRITES) {
            unsigned int i = table_writes - STANDBY_WRITES;
            assert(i < CONTROL_WRITES);
            assert(addr == control_addrs[i] && value == control_values[i]);
        }
        table_writes++;
    }
    return 0;
}

static int ofilm_pattern(struct ofilm *s) { assert(s->bars); return -EIO; }
static int ofilm_normal_orientation(struct ofilm *s)
{
    assert(s->lock && s->clock_on && !s->streaming);
    assert(table_writes == STANDBY_WRITES && !starts);
    return orient_fail ? -EIO : 0;
}

static int fail(void)
{
	return ++calls == fail_on ? -EIO : 0;
}

static int clk_rate_exclusive_get(struct clk *c)
{
	int ret = fail();

	assert(!c->lock);
	if (!ret)
		c->lock = 1;
	return ret;
}

static void clk_rate_exclusive_put(struct clk *c)
{
	assert(c->lock == 1 && !c->on);
	c->lock = 0;
}

static unsigned long clk_get_rate(struct clk *c)
{
	return c->rate;
}

static int gpiod_direction_output(struct gpio_desc *g, int value)
{
	int ret = fail();

	assert(value == 1);
	if (!ret)
		g->value = value;
	return ret;
}

static int gpiod_set_value_cansleep(struct gpio_desc *g, int value)
{
	int ret = fail();

	if (value && reset_error)
		return -EIO;
	if (!value)
		assert(rails[0].on && rails[1].on && rails[2].on);
	if (!ret)
		g->value = value;
	return ret;
}

static int regulator_set_voltage(struct regulator *r, int min, int max)
{
	int ret = fail();

	assert(min == max && min == supplies[r->index].uv);
	assert(reset.value == 1);
	if (!ret)
		r->uv = min;
	return ret;
}

static int regulator_enable(struct regulator *r)
{
	int ret = fail();

	assert(!r->on && reset.value == 1 && clock.lock);
	for (int i = 0; i < r->index; i++)
		assert(rails[i].on);
	if (!ret)
		r->on = 1;
	return ret;
}

static int regulator_get_voltage(struct regulator *r)
{
	int ret = fail();

	assert(r->on);
	return ret ? ret : r->uv - mismatch;
}

static int regulator_disable(struct regulator *r)
{
	assert(r->on && reset.value == 1 && !clock.on);
	for (int i = r->index + 1; i < 3; i++)
		assert(!rails[i].on);
	disable_steps++;
	if (r->index == busy_rail)
		return -EIO;
	r->on = 0;
	return 0;
}

static int clk_prepare_enable(struct clk *c)
{
	int ret = fail();

	assert(c->lock && rails[0].on && rails[1].on && rails[2].on);
	assert(!reset.value);
	if (!ret)
		c->on = 1;
	return ret;
}

static void clk_disable_unprepare(struct clk *c)
{
	assert(c->on);
	c->on = 0;
}

#define MEDIA_PAD_FL_SINK 1U
#define PTR_ERR(p) ((intptr_t)(p))
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define ERR_PTR(err) ((void *)(intptr_t)(err))

static struct media_pipeline *media_pad_pipeline(struct media_pad *pad)
{
	return pad->pipeline;
}

static struct media_pad *media_pad_remote_pad_unique(struct media_pad *pad)
{
	return pad->remote ? pad->remote : ERR_PTR(-ENOLINK);
}

static bool is_media_entity_v4l2_subdev(struct media_entity *entity)
{
	return entity->is_subdev;
}

static struct v4l2_subdev *media_entity_to_v4l2_subdev(struct media_entity *entity)
{
	return entity->sd;
}

static struct device_node *of_fwnode_handle(struct device_node *node)
{
	return node;
}

static int media_entity_get_fwnode_pad(struct media_entity *entity,
				      struct device_node *node, unsigned long flags)
{
	assert(flags == MEDIA_PAD_FL_SINK && entity->ops->get_fwnode_pad);
	return node->index;
}

static void usleep_range(unsigned int low, unsigned int high)
{
	assert(low <= high);
}
'''

CASES = r'''
static struct ofilm fresh(void)
{
	memset(rails, 0, sizeof(rails));
	for (int i = 0; i < 3; i++)
		rails[i].index = i;
	clock = (struct clk){ .rate = CANNON_OV8856_XCLK };
	reset = (struct gpio_desc){ .value = 1 };
	calls = fail_on = reset_error = disable_steps = 0;
	busy_rail = -1;
	mismatch = false;
    client.addr = CANNON_OV8856_I2C_ADDR;
    exposure = (struct mock_ctrl){ .val = OFILM_EXP_DEFAULT, .cur.val = OFILM_EXP_DEFAULT };
    gain = (struct mock_ctrl){ .val = OFILM_GAIN_DEFAULT, .cur.val = OFILM_GAIN_DEFAULT };
    standby_error = 0;
    warnings = errors = 0;
    reads = write_attempts = table_writes = starts = stops = 0;
    write_fail = read_fail = mode_select = orient_fail = diagnostic_calls = 0;
    chip_id = CANNON_OV8856_CHIP_ID;
	return (struct ofilm){
		.client = &client, .csi2 = { .num_data_lanes = 2 },
		.xclk = &clock, .exposure = &exposure, .gain = &gain,
		.reset = &reset,
		.rails = { &rails[0], &rails[1], &rails[2] },
	};
}

static void quiescent(const struct ofilm *s)
{
	assert(!s->clock_on && !s->reset_owned && !s->rate_locked && !s->rail_mask);
	assert(!clock.on && !clock.lock && reset.value == 1);
	for (int i = 0; i < 3; i++)
		assert(!rails[i].on);
}

static void check_pipeline(void)
{
	struct ofilm s = fresh();
	struct media_pipeline primary, foreign;
	struct device_node peer = { .index = 2 }, parent;
	struct device dev = { .of_node = &parent };
	struct v4l2_subdev sd = { .dev = &dev };
	struct media_entity_ops ops = { .get_fwnode_pad = true };
	struct media_entity entity = { .is_subdev = true, .sd = &sd, .ops = &ops };
	struct media_pad sink = {
		.pipeline = &primary, .entity = &entity, .flags = MEDIA_PAD_FL_SINK,
		.index = 2
	};

	assert(ofilm_validate_pipeline(&s) == -ENOLINK);
	s.pad.pipeline = &primary;
	assert(ofilm_validate_pipeline(&s) == -ENOLINK);
	s.pad.remote = ERR_PTR(-ENOTUNIQ);
	assert(ofilm_validate_pipeline(&s) == -ENOTUNIQ);
	s.pad.remote = &sink;
	s.peer = &peer;
	s.peer_parent = &parent;
	assert(!ofilm_validate_pipeline(&s));

	sink.pipeline = &foreign;
	assert(ofilm_validate_pipeline(&s) == -ENOLINK);
	sink.pipeline = &primary;
	sink.flags = 0;
	assert(ofilm_validate_pipeline(&s) == -ENOLINK);
	sink.flags = MEDIA_PAD_FL_SINK;
	entity.is_subdev = false;
	assert(ofilm_validate_pipeline(&s) == -ENOLINK);
	entity.is_subdev = true;
	entity.ops = NULL;
	assert(ofilm_validate_pipeline(&s) == -ENOLINK);
	entity.ops = &ops;
	ops.get_fwnode_pad = false;
	assert(ofilm_validate_pipeline(&s) == -ENOLINK);
	ops.get_fwnode_pad = true;
	dev.of_node = &peer;
	assert(ofilm_validate_pipeline(&s) == -ENOLINK);
	dev.of_node = &parent;
	peer.index = 3;
	assert(ofilm_validate_pipeline(&s) == -ENOLINK);
	peer.index = 2;
	assert(!ofilm_validate_pipeline(&s));
	assert(calls == 0);
	puts("media pipeline: 10 invalid combinations blocked before power");
}

static void check_stream(void)
{
    struct media_pipeline primary;
    struct device_node peer = { .index = 2 }, parent;
    struct device dev = { .of_node = &parent };
    struct v4l2_subdev sd = { .dev = &dev };
    struct media_entity_ops ops = { .get_fwnode_pad = true };
    struct media_entity entity = { .is_subdev = true, .sd = &sd, .ops = &ops };
    struct media_pad sink = { .pipeline = &primary, .entity = &entity,
                              .flags = MEDIA_PAD_FL_SINK, .index = 2 };
    struct ofilm s = fresh();

    assert(ofilm_s_stream(&s.sd, 1) == -ENOLINK);
    assert(!calls && !reads && !write_attempts);
    for (unsigned int i = 0; i < 8 + START_WRITES; i++) {
        int expected = -EIO;
        s = fresh();
        s.pad.pipeline = &primary;
        s.pad.remote = &sink;
        s.peer = &peer;
        s.peer_parent = &parent;
        if (i == 0) { chip_id ^= 1; expected = -ENODEV; }
        else if (i == 1) { mode_select = 1; expected = -EBUSY; }
        else if (i == 2 || i == 3) { read_fail = i - 1; }
        else if (i == 4) { client.addr ^= 1; expected = -EINVAL; }
        else if (i == 5) { s.csi2.num_data_lanes = 1; expected = -EINVAL; }
        else if (i == 6) { orient_fail = 1; }
        else if (i == 7) {
            peer.index = 3; expected = -ENOLINK;
        } else { write_fail = i - 7; }

        assert(ofilm_s_stream(&s.sd, 1) == expected);
        assert(!starts && !s.streaming && !s.lock && !diagnostic_calls);
        if (i < 6 || i == 7)
            assert(!write_attempts);
        if (i == 7) {
            assert(!reads && !calls);
            peer.index = 2;
        }
        if (i == 6)
            assert(table_writes == STANDBY_WRITES);
        if (i > 7)
            assert(write_attempts == write_fail && table_writes == write_fail - 1);
        quiescent(&s);
    }

    s = fresh();
    s.pad.pipeline = &primary;
    s.pad.remote = &sink;
    s.peer = &peer;
    s.peer_parent = &parent;
    s.bars = true;
    assert(ofilm_s_stream(&s.sd, 1) == -EIO);
    assert(!starts && !s.streaming);
    quiescent(&s);
    s = fresh();
    s.pad.pipeline = &primary;
    s.pad.remote = &sink;
    s.peer = &peer;
    s.peer_parent = &parent;
    /* An earlier rejected S_CTRL can leave pending values behind.
     * On restart, only the previously committed defaults may be written.
     */
    exposure.val = OFILM_EXP_DEFAULT + 16;
    gain.val = OFILM_GAIN_DEFAULT + 2;
    assert(!ofilm_s_stream(&s.sd, 1));
    assert(s.streaming && !s.lock && starts == 1 && write_attempts == START_WRITES &&
           table_writes == STANDBY_WRITES + CONTROL_WRITES);
    assert(!ofilm_s_stream(&s.sd, 1) && starts == 1);
    assert(!ofilm_s_stream(&s.sd, 0));
    assert(stops == 1 && !s.streaming && !diagnostic_calls);
    quiescent(&s);
    printf("stream: %u startup failure cases leave the sensor off; happy path writes START once\n",
           8U + START_WRITES + 2U);
}

static void check_failed_standby(void)
{
    /* Only software return codes and retained ownership are modeled. */
    for (int i = 0; i < 3; i++) {
        struct ofilm s = fresh();

        assert(!ofilm_power_on(&s));
        s.streaming = true;
        standby_error = -EREMOTEIO;
        reset_error = i == 1;
        busy_rail = i == 2 ? 2 : -1;
        assert(ofilm_s_stream(&s.sd, 0) == (i ? -EIO : 0));
        assert(!s.lock && !s.streaming && !s.clock_on && !s.rate_locked);
        assert(!stops && warnings == 1 && errors == (unsigned int)(i != 0));
        if (!i) {
            assert(disable_steps == 3);
            quiescent(&s);
        } else {
            assert(s.rail_mask == 7 && s.reset_owned == (i == 1));
            assert(disable_steps == (i == 2 ? 1 : 0));
        }
    }
    puts("streamoff: standby error with successful power-off, reset failure, and top rail failure");
}

int main(void)
{
	struct ofilm s = fresh();
	unsigned int steps;

	assert(!ofilm_power_on(&s));
	assert(s.rail_mask == 7 && !reset.value && clock.on);
	steps = calls;
	assert(!ofilm_power_off(&s));
	assert(disable_steps == 3);
	quiescent(&s);
	assert(!ofilm_power_off(&s) && disable_steps == 3);
	for (unsigned int i = 1; i <= steps; i++) {
		s = fresh();
		fail_on = i;
		assert(ofilm_power_on(&s) == -EIO);
		assert(!ofilm_power_off(&s));
		quiescent(&s);
	}

	s = fresh();
	clock.rate = 19200000;
	assert(ofilm_power_on(&s) == -EINVAL && calls == 1);
	assert(!ofilm_power_off(&s));
	quiescent(&s);
	s = fresh();
	mismatch = true;
	assert(ofilm_power_on(&s) == -EINVAL && s.rail_mask == 1);
	assert(!ofilm_power_off(&s));
	quiescent(&s);

	for (int i = 2; i >= 0; i--) {
		s = fresh();
		assert(!ofilm_power_on(&s));
		busy_rail = i;
		assert(ofilm_power_off(&s) == -EIO);
		assert(s.rail_mask == (1UL << (i + 1)) - 1);
		assert(!clock.on && !clock.lock && reset.value == 1);
		busy_rail = -1;
		assert(!ofilm_power_off(&s));
		quiescent(&s);
	}

	s = fresh();
	assert(!ofilm_power_on(&s));
	reset_error = 1;
	assert(ofilm_power_off(&s) == -EIO && disable_steps == 0);
	assert(s.reset_owned && !clock.on && s.rail_mask == 7);
	reset_error = 0;
	assert(!ofilm_power_off(&s));
	quiescent(&s);

	printf("power lifecycle: %u startup faults, 4 shutdown faults, "
	       "voltage/clock mismatch and repeated stop passed\n", steps);
	check_pipeline();
	check_stream();
	check_failed_standby();
	return 0;
}
'''


def main():
    with tempfile.TemporaryDirectory(prefix="cannon-camera-power-") as work:
        src = Path(work) / "test.c"
        exe = Path(work) / "test"
        src.write_text(MOCK + SOURCE[START:END] + CASES)
        command = shlex.split(os.environ.get("CC", "cc"))
        subprocess.run(command + ["-std=c11", "-Wall", "-Wextra", "-Werror",
                                  "-I", str(DRIVER.parent), str(src), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
