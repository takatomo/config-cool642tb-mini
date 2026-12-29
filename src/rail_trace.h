/* SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* 右手だけ。通知に含めるのは種類、左右の区別とステータス番号のみ。 */
void rail_note(char kind, uint8_t side, uint8_t value, uint8_t detail, bool usb);
void rail_report(bool previous, char *out, size_t size);
void rail_meta(bool previous, char *out, size_t size);
void rail_boot(uint32_t reason, uint8_t streak, int fault);
int rail_lf_source(void);
