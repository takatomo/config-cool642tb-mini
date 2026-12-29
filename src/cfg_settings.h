/*
 * nakano 設定モジュール：数値の設定の一覧（キー・範囲・既定値・保存）
 *
 * 設定アプリからは「get <キー>」「set <キー> <値>」で読み書きする。
 * 値はフラッシュに保存され（"nakano/s/<キー>"）、起動時に読み戻される。
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdint.h>
#include <stddef.h>

enum nakano_setting_id {
    /* トラックボール */
    NS_TB_CPI,        /* センサーの解像度（CPI）200〜3200、200刻み */
    NS_TB_SPEED,      /* ポインタの速さ（%）10〜400 */
    NS_TB_ACCEL,      /* 加速（0=なし〜10=強い） */
    NS_TB_AM_ON,      /* オートマウスレイヤー（0/1） */
    NS_TB_AM_MS,      /* オートマウスレイヤーが外れるまでの時間（ms） */
    NS_TB_SCROLL_DIV, /* スクロールレイヤーで1段スクロールするのに必要な移動量（小さいほど速い） */
    NS_TB_SCROLL_INV, /* トラックボールのスクロールの上下を逆に（0/1） */
    NS_TB_SMART,      /* 賢い補正 0=何もしない 1=自動（データシートどおり） 2=常に有効 3=常に無効 */
    NS_TB_AWAKE,      /* センサーを休止させない（0/1） */
    NS_TB_SQUAL_MIN,  /* 見え方（SQUAL）がこれ未満の動きは捨てる（0=捨てない） */
    NS_TB_JITTER,     /* 止まった状態からの小さな動きを無視する量（0=なし） */
    NS_TB_AM_LAYER,   /* オートマウスレイヤーの番号（0=使わない） */
    NS_TB_SCR_MODES,  /* スクロールにするレイヤーと向き（レイヤーごとに 2 ビット：0=しない 1=縦横 2=縦だけ 3=横だけ） */
    NS_TB_ROT,        /* センサーの取り付けの向き（時計回りに 90° 単位：0=0° 1=90° 2=180° 3=270°） */
    NS_TB_HSCROLL_INV, /* 横スクロールの向きを逆にする（0/1） */
    NS_TB_AM_THR,     /* オートマウスレイヤーに入る動きの大きさ */
    NS_TB_RATE,       /* PC に送る回数（0=毎秒 125 回、1=毎秒 250 回） */
    NS_TB_PREC_LAYERS, /* 精密モードにするレイヤー（ビット。レイヤーの ID） */
    NS_TB_PREC_PCT,   /* 精密モードの速さ（いつもの速さの何 %） */
    NS_TB_BM_TICK,    /* ボールのモード：キーを 1 回送るのに必要な動きの量（小さいほど速い） */
    NS_TB_GS_THR,     /* ジェスチャー：方向が決まる動きの量 */
    NS_TB_SNAP,       /* 直線補正 0=しない 1=いつも 2=精密モードのときだけ */
    NS_TB_AM_EXIT,    /* オートマウスの戻り方（ビット）1=時間では戻らない 2=クリックしたら戻る 4=ほかのキーを押したら戻る */
    /* エンコーダー */
    NS_ENC_MODE,      /* 回したときの動作（0〜7） */
    NS_ENC_INV,       /* 回す向きを逆に（0/1） */
    NS_ENC_TAPS,      /* 1目盛りあたりの回数（1〜5） */
    /* 入力 */
    NS_HOST_JIS,      /* PC側の配列が JIS（日本語キーボード）なら 1 */
    NS_HOST_IME,      /* Windows で日本語入力をオン/オフするキー 0=変換/無変換 1=LANG1/LANG2（Mac はいつも かな/英数） */
    /* Mac / Windows */
    NS_OS_MAC,        /* いまの PC 0=Windows 1=Mac */
    NS_OS_SWAP,       /* Mac のとき Ctrl と ⌘ を入れ替える（0/1） */
    NS_OS_LAYER,      /* Mac のときに重ねるレイヤー（0=なし） */
    /* 電源 */
    NS_PWR_LINK_REST,
    NS_PWR_LINK_REST_S,
    NS_PWR_SLEEP_MIN, /* 操作しないとき完全に眠るまでの分数（0=眠らない） */
    /* 電池 */
    NS_BAT_MODE,      /* 残量の計算 0=これまでの式 1=直線（下の2つ） 2=ZMK標準（リチウムイオン） */
    NS_BAT_MIN_MV,    /* 直線のときの「空」の電圧（mV） */
    NS_BAT_MAX_MV,    /* 直線のときの「満タン」の電圧（mV） */
    NS_BAT_AVG,       /* 平均する測定の回数（1〜10） */
    NS_LED_BOOT,      /* 起動時の LED 0=表示しない 1=色 2=点滅の回数 */
    NS_BAT_REPORT,    /* PC に知らせる残量 0=右手だけ 1=左右の少ないほう 2=左右の平均 */
    NS_COUNT
};

int32_t nakano_setting_get(enum nakano_setting_id id);
/* 名前で値を変える（設定アプリの set と同じ。保存もする）。成功で 0 */
int nakano_setting_set_key(const char *key, int32_t value);

/* 外向けのコマンド処理用 */
int nakano_setting_find(const char *key);
const char *nakano_setting_key(int idx);
int nakano_setting_set_by_index(int idx, int32_t value, int32_t *applied);
int32_t nakano_setting_get_by_index(int idx);
void nakano_setting_range(int idx, int32_t *min, int32_t *max, int32_t *def);
void nakano_settings_reset_all(void);

/* 各機能が「値が変わったとき」に呼ばれる関数（それぞれのファイルで定義。未使用なら弱い既定版） */
void nakano_trackball_settings_changed(void);
void nakano_power_settings_changed(void);
void nakano_battery_settings_changed(void);
