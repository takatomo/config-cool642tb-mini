# 設定モジュールの試験

`tests/run.sh` で、ZMK のシミュレーター上で動かして確かめます（実機は不要）。

| フォルダ | 内容 |
|---|---|
| `combo/` | ZMK 本体のコンボの試験 26 件（`zmk/app/tests/combo`、MIT License, Copyright The ZMK Contributors）を、`compatible` を `nakano,combos` に変えたもの。自作のコンボ処理が ZMK 本体と同じ結果を出すことを確かめる |
| `hold-tap/` | ZMK 本体の hold-tap の試験 82 件（`zmk/app/tests/hold-tap`、MIT License, Copyright The ZMK Contributors）を、`compatible` を `nakano,behavior-hold-tap` に変えたもの |
| `hold-tap-runtime/` | 長押しとみなす時間を実行中に変えると、判定が変わることの試験 2 件 |
| `jis/` | JIS 変換の試験 6 件（記号キー、Shift を押しながら、Shift を先に離す、US 設定のときは何もしない、半角/全角キーの置き換えの US と JIS） |
| `enc/` | エンコーダー（ホイール）の試験 8 件。回したときの動作（`rotate`）、レイヤーごとの既定（`layer-default`）、24 クリックのホイールで 1 クリック = 1 回になること（ZMK 本体の読み取り `wheel`、左手の省電力の読み取り `wheel-low-power`）、でたらめな回し方と速いはじき（`-random`）、片方だけ閉じた位置で止まる品（`-odd`）、線にコンデンサが付いた基板（`-capacitor`）、速く回して止めたあとに、スクロール・キー・マクロが出続けないこと（`fast-spin`。`spin_sim.c` が、右手に届くのと同じお知らせを流す）。接点と線は `wheel_sim.c` がまねる。別のでたらめを試すときは、ビルド後に `WHEEL_SIM_SEED=<数> zmk.exe` |
| `tap-dance/` | タップダンスの試験 4 件（1 回押し、2 回押し、長押しでレイヤー、待っている間にほかのキー） |
| `key-override/` | キーの置き換えの試験 1 件（Shift + BackSpace → Delete） |
| `ball/` | ボールの動きの使い道の試験 4 件（ボールのモード「矢印」、Mac での「元に戻す」、ジェスチャー、直線補正）。&nkmv でボールが動いたことにする |
| `am/` | オートマウスの戻り方の試験 3 件（クリックで戻る、ほかのキーで戻る（Shift では戻らない）、戻るキーと日本語入力のオン・オフ）。ドライバの代わりに、試験用の仮のオートマウスを使う |
| `os/` | Mac / Windows の切り替えの試験 1 件（Ctrl と ⌘ の入れ替え、Mac 用のレイヤーを重ねる） |
| `macro/` | マクロの試験 3 件（キーの順番、待ち時間、マウスのクリック・スクロール・ポインタの移動・レイヤーの移動） |
| `batlog/` | 電池の減り方の記録（`test_batlog.c`：`cc -std=gnu11 -o /tmp/t tests/batlog/test_batlog.c && /tmp/t`）と、残り日数の予測（`predict.mjs`：`node tests/batlog/predict.mjs`。予測の式とは別の作りの、作りものの電池で、幅に入る割合を確かめる。本物の電池では確かめていない）の試験。ZMK のシミュレーターは使わない |

使い方：`ZMK_APP=<zmk/app のパス> ./tests/run.sh`（フォルダ名を付けるとそれだけ。例：`./tests/run.sh macro`）。

ZMK を更新したときは、必ずこれを流してから書き込んでください。
