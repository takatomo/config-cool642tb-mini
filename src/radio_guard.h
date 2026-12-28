/* SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>
#include <stdint.h>

/* 右手のみ。異常時に記録する値は原因番号1バイトだけ。 */
#define RADIO_FAULT_ENCODE(r) (0x52460000u | (((~(r)) & 255u) << 8) | ((r) & 255u))
extern volatile uint32_t radio_fault_word;
void radio_guard_read(const char *cmd, char *out, size_t size);
