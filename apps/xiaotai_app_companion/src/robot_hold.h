// SPDX-License-Identifier: MIT
#pragma once
#include <stdbool.h>

/* Optional board bridge for the live viewer's hold controls. */
extern bool ws_robot_hold_start(int direction, unsigned ttl_ms) __attribute__((weak));
extern bool ws_robot_hold_refresh(unsigned ttl_ms) __attribute__((weak));
extern void ws_robot_hold_stop(void) __attribute__((weak));
extern int ws_robot_servo_get(void) __attribute__((weak));
extern bool ws_robot_servo_set(int angle) __attribute__((weak));
