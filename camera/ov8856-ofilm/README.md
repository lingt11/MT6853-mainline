# Cannon OV8856 OFILM sensor subdevice (unwired)

This is the sensor side of a Linux V4L2 pipeline. It is not a capture
driver, a DT overlay or a stock HAL port. The production kernel config,
DTB and ramdisk are untouched. Without an explicitly authored DT node,
the module does not discover or power a sensor. Probe does not read or
write camera registers, deassert reset, or enable rails/clock. No sensor
character device is exposed by the driver.

## Evidence and target

Validated target source (board, not proof of the fitted unit):

- Android board `cust_cannon_camera.dtsi` marks CAM2/MAIN2 as either
  OV8856 OFILM **or** OV02B10 OFILM. It maps RESET to GPIO56 (assert
  low), MCLK pin to GPIO51/CMMCLK2, and CAM2 core rail enable to
  GPIO82 (high-on). CAM3 also names GPIO82; do not claim it twice or
  toggle it outside the shared regulator model. PMIC IO is VCAMIO;
  analog is FAN53870 L6 or PM8008 L6. The vendor regulator code switches
  suffixes when `camera_power == 2`. Confirm the fitted regulator and
  board SKU, do not use the driver as a module-discovery mechanism.
- The `k6853v1_64_6360.dws` board worksheet gives `CAMERA_MAIN_TWO`
  as I2C channel 8, 8-bit write address 0x6c (Linux 0x36). Vendor
  `mt6853.dts` maps that controller to 0x11d02000; Linux adapter
  numbering need not be 8. Camera EEPROM presence alone cannot prove
  the sensor model. Do not scan GPIO/I2C to identify an unfitted module.
- Vendor `imgsensor_cfg_table.c` names MAIN2 I2C DEV2, and its OV8856
  power sequence is RESET asserted 10 ms; DOVDD 1.8 V, AVDD 2.8 V and
  DVDD 1.2 V (1 ms each); release RESET 10 ms; MCLK on 1 ms. The clock
  consumer expects a verified CCF provider at 24 MHz and does not
  change its rate. The stock cam sensor is configured for 8 mA clock
  drive; translate the setting through the selected pin controller, not
  by copying downstream pinctrl's encoded value.
- The OFILM driver `ov8856ofilm_mipiraw_Sensor.c` (SHA-256
  `118cc4280b5a5b80fef8b62e46e22c4b2ccfedc47d84a5a13cdbbfb7c0e986c8`)
  reports chip ID 0x885a at 0x300b/0x300c, two D-PHY data lanes,
  24 MHz, preview 1632x1224, HTS 1932, VTS 2482 and pixel rate
  144 MHz. Candidate wire frequency is 360 MHz
  (144 MHz x 10 bits / 2 lanes / DDR); verify link timing on the actual
  PHY rather than copying the vendor settle-count as a duration.
- The vendor driver declares `SENSOR_OUTPUT_FORMAT_RAW_B` (first
  pixel blue), `IMAGE_NORMAL`, and runs the corresponding six
  mirror-register updates after preview selection. This subdevice
  reproduces those six updates before stream-on. It advertises only
  `SBGGR10_1X10`, conditioned on a board declaration of verified BGGR.
  Validate the first-frame Bayer order with a known scene before color
  profiling. The sensor side does not assert DMA packing, pitch,
  color correction, orientation metadata, OTP or ISP tuning.

## DT contract (no enabled example)

Only an installer with verified electrical routing and a receiver driver
should make the following node:

- Root compatible includes `xiaomi,cannon`; I2C sensor compatible is
  `xiaomi,cannon-ov8856-ofilm`, `reg = <0x36>`, and
  `xiaomi,verified-bayer-order = "bggr"` is an explicit assertion, not
  a firmware probing instruction.
- One each of `dovdd-supply`, `avdd-supply`, `dvdd-supply` with real
  regulator phandles; `reset-gpios` active-low and dedicated to this
  sensor; `clock-names = "xclk"` and measured 24 MHz CMMCLK2.
- A single reciprocal CSI-2 D-PHY endpoint, an enabled receiver device
  with an explicit `get_fwnode_pad` mapper to the matching V4L2 sink pad
  in the same running media pipeline, explicit `clock-lanes` and distinct
  `data-lanes` as verified for that board, and sole link frequency
  360000000 Hz. Start only after the receiver has locked and built the
  media pipeline, configured PHY/route, and armed its own safe capture
  buffer. Do not identify CSI input from the camera index alone.

The driver validates regulator voltages after enable, holds the CCF rate
for the entire transaction, checks ID and standby before the software
reset/table writes, and applies a single explicit stream-on. A failed
start or stop attempts to assert RESET, gate clock and disable rails in
reverse order. If RESET or any disable fails, it logs failure, retains
outstanding rail references for retry, and system suspend refuses the
non-quiescent sensor. There are no manual sysfs bind/unbind attributes.
Do not dynamically unload this module or unbind its parent controller.
I2C remove cannot veto teardown, so retained regulator references do not
survive teardown. If stop cannot be verified, do not unload, rebind or
suspend: shut down and fully power-cycle the device. No runtime PM
callback enables the sensor. It holds resources only
during an active stream or a reported incomplete shutdown, and refuses
system suspend while either condition persists. Stop the media pipeline
before suspend/unbind.
The receiver must synchronously quiesce its subdevice users in async unbind.

## Verification and remaining scope

- Host register-table test: `cc -Wall -Wextra -Werror test-mode.c -o /tmp/ofilm-mode && /tmp/ofilm-mode`.
  The table is the stock non-FACTORY 191-write init and 50-write preview,
  excluding the latter's final streaming command. Orientation and bus
  operations are in the sensor driver, not exercised by this host test.
- Host failure injection: `python3 test-power.py` exercises the actual
  power sequencing functions under mocked regulator, GPIO and clock
  APIs, including every enable-stage error, retries and graph negatives. It is not a
  substitute for electrical verification.
- Enable MEDIA_SUPPORT, VIDEO_DEV, MEDIA_CONTROLLER, VIDEO_V4L2_SUBDEV_API,
  V4L2_FWNODE/V4L2_ASYNC in a separate build config. In the RC6 media Kconfig
  the in-tree OV8856 module selects those core dependencies; do **not**
  use its firmware compatible for the 24 MHz variant. Against a completed
  configured kernel tree with its matching Module.symvers:
  `make -C <kernel-build-dir> ARCH=arm64 LLVM=1 M="$PWD" modules`.
  An ARM64 object-only Kbuild run is not a linked module or on-device test.
- Sensor-only first test (only after verifying fitted module and all
  resources above): no supply/clock toggles at driver probe, media graph
  binds unique source/receiver; use a validated receiver or lab fixture
  to control the pipeline and observe MCLK, voltages, ID 0x885a and LP/HS.
  Stop it and verify clock off/reset asserted/rail references gone;
  repeat and check suspend and an intentionally absent sensor on the
  isolated fixture, without testing hot unbind. Never try on an unidentified module or shared
  GPIO claimed by another driver.
- A complete capture additionally requires board CSI lane/port mapping,
  receiver pin/PHY mux and settle sequence, CAMSYS domains/clocks/resets,
  a proven SENINF-to-CAMSV route, CAMSV IMGO size/stride/RAW10 packing,
  IOMMU/larb mappings, IRQ/frame ownership, and a tested drain/reset path.
  Exact stock CAMSV register definitions give IMGO base, FBC and TG/IRQ,
  but observed RAW ISP XSIZE/format definitions are not CAMSV evidence.
  Vendor SENINF kernel code exports MMIO to its Android camera stack;
  no equivalent native receiver program or frame capture was verified.
  A passing frame requires a real delivered VB2 buffer with valid
  pattern/Bayer and repeated streaming/clean DMA stop, not just chip ID,
  node registration, SOF or PASS1 IRQ.
