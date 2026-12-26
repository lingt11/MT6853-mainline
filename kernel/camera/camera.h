/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef CANNON_CAMERA_H
#define CANNON_CAMERA_H

extern struct platform_driver cam_driver;
extern struct i2c_driver cam_power_driver;
int install_overlay(void);
void uninstall_overlay(void);

#endif
