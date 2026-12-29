#!/bin/sh
# 設定モジュール（src/）の動作を、ZMK のシミュレーター（PC 上で動く試験用の ZMK）で確かめる。
#
# 使い方（ZMK の開発環境が入っている PC で）:
#   ZMK_APP=/path/to/zmk/app ./tests/run.sh            … すべて
#   ZMK_APP=/path/to/zmk/app ./tests/run.sh jis        … tests/jis だけ
#
# 中身:
#   tests/combo … ZMK 本体のコンボの試験（zmk/app/tests/combo、MIT）を、compatible を
#                 nakano,combos に変えただけのもの。ZMK 本体のコンボと同じ結果になることを確かめる
#   tests/jis   … JIS 変換（host.jis=1）の試験。host.jis=0 なら何も変えないこと、半角/全角キーの置き換えも確かめる
#   tests/enc   … エンコーダー（nakano,behavior-sensor-rotate-runtime）と、左手のホイールの読み取り（nakano,wheel）の試験
#   tests/hold-tap … ZMK 本体の hold-tap の試験（zmk/app/tests/hold-tap、MIT）を、compatible を
#                 nakano,behavior-hold-tap に変えただけのもの（&mt / &lt も置き換え）
#   tests/hold-tap-runtime … 長押し時間を実行中に変えると判定が変わることの試験
#   tests/tap-dance … タップダンス（nakano,behavior-tap-dance）の試験
#   tests/key-override … キーの置き換え（Shift + BackSpace → Delete）の試験
#   tests/ball  … ボールのモード・ジェスチャー・直線補正（試験用の &nkmv でボールが動いたことにする）
#   tests/am    … オートマウスの戻り方と戻るキー
#   tests/os    … Mac / Windows の切り替え
#   tests/macro … マクロ（nakano,behavior-macro）の試験。キーの順番（run）、待ち時間（timing）、マウスやレイヤー（mouse）
set -e
here=$(cd "$(dirname "$0")" && pwd)
: "${ZMK_APP:?ZMK_APP に zmk/app のパスを入れてください}"
target="$here/${1:-}"
cd "$ZMK_APP"
ZMK_EXTRA_MODULES="$here/.." ./run-test.sh "$target"
