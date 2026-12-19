# MediaTek DSI power-lifecycle regression

Apply the repository patch to MT6853-mainline first. Then apply
`kernel/cannon.patch` once, in its entirety, to a clean Linux 7.4-rc6 tree.
The appended DSI hunk expects the preceding Cannon hunks; do not apply it
twice or use it directly on untouched upstream source.

```sh
python3 kernel/tests/dsi-running-regression.py /path/to/patched/linux/drivers/gpu/drm/mediatek/mtk_dsi.c
```

The host fixture extracts the actual driver callbacks and stubs the kernel
API, not the panel hardware. It checks unsupported format and zero lanes,
HS clock/PHY/engine clock/digital clock failure, DDP and bridge references
in both acquisition orders, unlatching after recovery, and the powered
DDP-only window for J22 panel unprepare. The known-power-failure guard is
limited to Cannon; legacy, not-known-failed transfer behavior is unchanged.

Real checks: on a recoverable Cannon setup, verify first modeset, DPMS
blank/unblank and repeated suspend/resume with kernel logs, then normal
shutdown/reboot. This patch does not change the LK or IOMMU handoff and was
not flashed or tested on a handset.
