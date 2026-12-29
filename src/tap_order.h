/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>
void personal_pending_tap(uint32_t position, int64_t press, int64_t deadline);
void personal_before_chord(uint32_t position, int64_t timestamp);
void personal_interrupt_backspace(uint32_t position, int64_t timestamp);
