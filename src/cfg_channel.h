/*
 * nakano 設定モジュール：設定アプリとのやり取り（経路に依存しない部分）
 *
 * 1行1命令のテキスト（改行で終わる）でやり取りする。USB でも Bluetooth でも同じ。
 *
 *   送る                        返ってくる
 *   info                        ok info <版数> <キーボード名>
 *   txpwr                       ok txpwr <要求値> <PC接続の実際の値> <広告の実際の値>
 *   txpwr <-40〜8>              ok txpwr ...（変更して適用したあとの値）
 *   txpwr default               ok txpwr ...（ファームの既定値に戻す）
 *   tbq                         ok tbq <SQUAL> <シャッター> <SQUAL最小> <最大> <シャッター最大> <読み取り回数> <捨てた回数> <賢い補正 0=未 1=有効 2=無効>
 *                               <画素の平均> <最大> <最小>（-1 = 読めない）
 *                               （前回の tbq 以降の値。版数 3 から。画素は版数 4 から）
 *   ht count                    ok ht count <数>（長押し判定のある動作 nakano,behavior-hold-tap の数。版数 4 から）
 *   ht get <i>                  ok ht <i> <時間> <連打> <直前> <方式> <既定の時間> <既定の連打> <既定の直前> <既定の方式> <名前> <表示名>
 *   ht set <i> <時間> <連打> <直前> <方式>   変えて保存（ms。-1 = 使わない。方式 0〜3）→ ht get と同じ返事
 *   ht reset                    すべてキーマップの既定値に戻す
 *   tbframe                     センサーの画像（22×22）を撮る → ok tbframe 484（取得後センサーを初期化し直す）
 *   tbframe get <先頭>          ok tbframe <先頭> <16進で最大80画素>（各 0〜7f）
 *   bat                         ok bat <最後の電圧mV> <平均の電圧mV> <残量%> <測定の数> <左手の残量%（-1 = 不明）> <PC に知らせている残量%>（版数 6 から後ろ2つ）
 *   led show [1|2]              起動時の電池残量の LED を今すぐ表示（1 = 色、2 = 点滅の回数）
 *   name                        ok name <Bluetooth の名前>
 *   name set <名前>             Bluetooth の名前を変えて保存（1〜16 バイト）→ ok name <名前>
 *   name reset                  ファームの既定の名前に戻す
 *   list [<先頭>]               ok list <キー>...（入りきらないときは最後に +<続きの番号>）
 *   encb get|set|clear ...      エンコーダーのレイヤーごとの動作（enc_behavior.h）
 *   mac ...                     マクロ（macro_rt.h）
 *   kmset <レイヤーID> <位置> <behavior番号> <p1> <p2>   キーの割り当てを直接書く（Studio が受け付けない割り当て用。マウスの移動・スクロール、
 *                               F13〜F24 やかな・英数など番号が 0x68〜0xDF のキー）
 *   btp ...                     Bluetooth の接続先の状態・切り替え・登録の削除・メモ（bt_profiles.c）（版数 10 から）
 *   live / heat ...             押しているキー・レイヤー、押した回数（live.c）（版数 11 から）
 *   td ...                      タップダンス（tap_dance_rt.c）（版数 11 から）
 *   ko ...                      キーの置き換え（key_override.c）（版数 11 から）
 *   htk ...                     キーごとの長押しの時間（hold_tap_rt.c）（版数 11 から）
 *   tunnel                      ok tunnel ...（キーマップの通信の通り道の数。読み込みに失敗したときの原因調べ用。studio_tunnel.h）
 *   list / get <キー> / set <キー> <値> / range <キー> / defaults   数値の設定（cfg_settings.h）
 *   combo max / get / set / del / reset                          コンボ（cfg_channel.c の説明を参照）
 *   それ以外                    err <理由>
 *
 * 数値は dBm。127 は「未設定／未適用」。
 *
 * HID の経路では、32バイトのレポートに [0]=有効なバイト数(0〜31), [1..]=テキスト の形で詰める。
 * [0] の最上位ビットが 1 のレポートは、テキストではなく ZMK Studio の通信のバイト列（studio_tunnel.c。版数 3 から）。
 * 1行が1レポートに収まらないときは、続けて複数のレポートで送る（受け手は改行まで連結する）。
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/ring_buffer.h>

#define NAKANO_CFG_LINE_MAX 112
#define NAKANO_CFG_REPLY_MAX 200
#define NAKANO_CFG_REPORT_SIZE 32

struct nakano_cfg_channel {
    struct ring_buf *rx;
    struct k_work work;
    /* 返信を送る関数。ワークキューから呼ばれる（待ってもよい） */
    void (*send)(const char *text, size_t len);
    char line[NAKANO_CFG_LINE_MAX];
    size_t line_len;
    bool overflow;
    bool via_ble; /* Bluetooth の設定用 HID の通り道か（cfg_hid_ble.c が起動時に true にする） */
};

#define NAKANO_CFG_CHANNEL_DEFINE(_name, _send)                                                    \
    RING_BUF_DECLARE(_name##_rx, 256);                                                             \
    static struct nakano_cfg_channel _name = {.rx = &_name##_rx, .send = _send}

/* 起動時に1回呼ぶ */
void nakano_cfg_channel_init(struct nakano_cfg_channel *ch);

/* 受け取ったバイト列を渡す。割り込みや Bluetooth のコールバックから呼んでよい */
void nakano_cfg_channel_rx(struct nakano_cfg_channel *ch, const uint8_t *data, size_t len);

/* HID レポート（[0]=長さ, [1..]=データ）を受け取ったときに使う */
void nakano_cfg_channel_rx_report(struct nakano_cfg_channel *ch, const uint8_t *report,
                                  size_t len);

/* いま処理している命令が Bluetooth から来たか（命令の処理中だけ正しい） */
bool nakano_cfg_request_via_ble(void);
/* Bluetooth の設定用 HID でつながっている相手が、何番の接続先か（分からなければ -1。cfg_hid_ble.c） */
int nakano_cfg_hid_ble_profile(void);
/* ライブ表示・押した回数（live / heat ...。live.c）、タップダンス（td ...。tap_dance_rt.c） */
int nakano_live_cmd(const char *cmd, char *reply, size_t size);
int nakano_td_cmd(char *args, char *reply, size_t size);
/* Bluetooth の接続先の命令（btp ...。bt_profiles.c） */
int nakano_bt_profiles_cmd(const char *args, char *reply, size_t size);

/* トラックボールのセンサーの見え方の命令（tbq / tbframe。tb_view.c）。該当しなければ -ENOENT */
int nakano_cfg_trackball_cmd(const char *cmd, char *reply, size_t size);

/* 1行の命令を処理して返信文（改行なし）を作る。ワークキューから呼ぶこと */
void nakano_cfg_handle_line(char *cmd, char *reply, size_t reply_size);
