/* 休んでいる間だけ、左右の通信を減らす（link_rest.c） */
#pragma once
#include <zephyr/sys/util.h>
#if IS_ENABLED(CONFIG_NAKANO_LINK_REST)
void nakano_link_touch(void);            /* 操作があった（休んでいれば、元の速さに戻す） */
void nakano_link_settings_changed(void); /* 設定 pwr.link_rest・pwr.link_rest_s が変わった */
#else
static inline void nakano_link_touch(void) {}
static inline void nakano_link_settings_changed(void) {}
#endif
