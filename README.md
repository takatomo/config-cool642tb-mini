# cool642tb-mini 個人版 ｜ BobTail Firmware 18

[作者の第18版](https://github.com/na-ka-no/BobTail-Firmware/tree/30eba5e79ff219ccda36c603e12ccf0f510666ad) に [旧個人版](https://github.com/takatomo/config-cool642tb-mini/tree/e22b79f45b73f15af05023dd48af4710bc5bd69f) の入力操作を移植しました。再配布用の標準ファームと区別してください。

## ブランチの使い分け

- [`takatomo`](https://github.com/takatomo/config-cool642tb-mini/tree/takatomo) で個人用のファームウェアと[キーマップ](config/cool642tb-mini.keymap)を編集し、同じブランチへプッシュします。BobTail Firmware の更新もここで確認します。
- [`main`](https://github.com/takatomo/config-cool642tb-mini/tree/main) は[フォーク元の main](https://github.com/na-ka-no/config-cool642tb-mini/tree/main) に合わせます。こちらの `firmware/` は従来の標準版です。個人用の更新には使いません。

## 個人版の入手方法

[GitHub Actions の takatomo のビルド](https://github.com/takatomo/config-cool642tb-mini/actions/workflows/build.yml?query=branch%3Atakatomo) で成功した実行を開き、Artifacts から必要なものをダウンロードします。

- **TailTune** に、同じビルドのファームとキーマップを収録しています。展開して `TailTune.html` を開きます。
- **firmware** に、右手用 `keyboard_R.uf2`、左手用 `keyboard_L.uf2`、初期化専用 `settings_reset.uf2` を収録しています。右手だけの通常更新には `keyboard_R.uf2` だけを使います。初期化すると配列やペアリングが消えます。

TailTune に「右手修正候補」と表示されるのは、[実機に適用した版](https://github.com/takatomo/config-cool642tb-mini/commit/f498ccc475e48aee140ce86ac2ff4b3180b96215) の画面表記です。GitHub Pages が無効でもビルドと成果物の作成は実行されます。

## 使い方

- 右手の名前は `cool642tb-BT18`、左手は `cool642tb-BT18-L`。個人用の `TailTune.html` を Chrome で開き、右手を USB で接続して設定します。キーとポインターは USB と Bluetooth で使えます。設定変更は USB に限定しています。USB ログは出力しません。設定変更には信頼できる PC を使ってください。
- `Tab + Space` を 100ms 以内に重ねて矢印層へ。H/J/K/L は左/下/上/右。U は Page Down、I は Page Up。通常の Backspace と同じ位置にあった全ペアリング消去を無効にしました。
- 矢印層で B/V/C/X/Z が順に接続先 0/1/2/3/4 です。0〜2 は Mac、3・4 は Windows。接続先キーを押しても矢印層は保持します。USB 出力中は英数を予約しません。無線では選んだ接続先の暗号化・購読を最大 5 秒待ちます。初回ペアリングなどで間に合わなかったときは、接続後に J+K で英数にできます。
- `;` を 200ms 保持してから P を押すと Num Lock。P と `;` を 50ms 以内に重ねると、従来どおりボールでスクロールできます。U+I は文字として入力できます。右手のポインター操作 15 組は基本・Windows・スクロールの 3 層だけ。J+K は基本・Windows で 1 回が英数、2 回がかなです。
- トラックボールは 1000 CPI、加速なし、送信は毎秒 250 回、オートマウスはオフ。単発の動きを次の動きまで保留しない設定です。電池持ちを優先する場合は TailTune で毎秒 125 回に戻せます。左右のデバウンスは押下・解放とも 10ms。左ホイールは 24 ステップ・12 トリガーで、矢印層では Ctrl+Page Up / Down です。
- Bluetooth 再接続時に Ctrl や Alt などを押したままで、修飾キーが接続先へ届いていない場合は、通常クリックの誤送信を防ぐため、そのボタンを離すまでクリックを抑えます。いったんボタンと修飾キーを離して押し直してください。無線の長い滞留で送信待ちが満杯になった場合も、押下済みのキーを解放して全キーとボタンを離すまで待ちます。

## 変更を引き継ぐには

配列と固定動作は [個人キーマップ](config/cool642tb-mini.keymap) にあります。固定マクロ 35 個、タップダンス 19 個、修飾キーの分岐 8 個を移し、旧接続先マクロ 5 個を専用動作に置き換えました。TailTune のマクロとタップダンスの編集枠は追加用です。コンボは 20 枠中 18 枠を使います。レイヤーの番号、特に Windows の ID 1、矢印 4、スクロール 5 を維持してください。

右手のビルドでのみ [送信順の処理](src/hog_route.inc) を使用します。ZMK の原本は変更せず、ビルド先の `personal-hid/` に生成します。[CMake](cmake/hid_route.cmake) が ZMK の版を検査します。バージョン更新時は属性番号、接続先切替、全解放を再検証してください。個人版の無線処理の試験は `sh tests/bt_english/run.sh` で行います。

右手は [ZMK #3522](https://github.com/zmkfirmware/zmk/issues/3522) の対策として、左手の電池残量を通知する前と受け取った直後に送信元を確認します。PC との接続が切れても左手の残量を変更せず、左右の再接続処理は維持します。右手のビルド後に `python3 tests/split_battery/check.py <右手のビルド先>` で、生成したコードの切断処理と電池情報の受信処理を検査できます。

### J＋K の連打と確認方法

Mac と Windows の基本層で、J と K をほぼ同時に押して両方離します。1回で英数、すぐに同じ動きをもう1回するとかなです。2キーのずれは50ミリ秒未満、1回目の押し始めから2回目の同時押し成立までが200ミリ秒未満です。数字・記号・矢印・スクロールの層には作用しません。

同時押しが成立すると、J・K の入力を1個の仮想キーにまとめてから ZMK が連打を数えます。この順が逆だと、2回目の J か K が割り込んで英数が2回出ます。USB 読取命令 `radio order` の `ok order 1` は、実行中のファームで hold-tap、同時押し、ZMK の連打、キーマップの順に通知されることを示します。入力イベントは読みません。

ビルド後に `python3 tests/combo_dance/run.py <右手のビルド先> <zmkのディレクトリ>` を実行すると、実際の ELF にあるコンボと通知順を使い、キーを押す順番、離す順番、時間の境界、別の文字の割り込みをホスト上で再現できます。テストには Python の pyelftools と C コンパイラが必要です。

### 右手の Bluetooth と電池への切替

右手は旧個人版で使っていた 2 Mbps の通信に再び対応し、L2CAP の送信バッファ数を 5 に戻しました。通信速度は接続先と交渉します。一部 Windows 機では作者版の 1 Mbps 限定の方が安定する場合があります。前の対策版で試した高精度クロックの常時要求は外し、USB と無線のドライバーに任せます。設定の保存領域、Bluetooth の登録や暗号化条件、左手に変更はありません。個人版第18版からの更新では右手のアプリケーションだけを書き換えます。

USB 設定用 HID の読取命令は次の通りです。操作内容、アドレス、鍵を記録しません。無線では利用できません。

- `radio` は形式番号 2、HF クロック制御の状態、LF クロック源（1 は水晶、0 はその他、-1 は停止）、高精度クロック動作、USB 給電、起動時に読めたリセット情報、連続異常終了数、前回の異常種類（不明は -1）、起動後ミリ秒、履歴件数、出力先を返します。
- `radio 0` から `radio f` は新しい順に最大16件、`radio first` は USB 電源なしで初めて観測したホストとの切断や接続エラーです。起動後ミリ秒、種類（B 起動、U USB、C 接続、S 暗号化、D 切断、I 間隔変更）、相手（1 PC、2 左手）、状態を示す数値2個、USB 給電とクロック動作を含みます。この履歴は再起動で消えます。
- `radio rail` は今回、`radio prior` は再起動をまたいで RAM に残った直近の電源切替の記録です。起動時に USB がない場合も観測を始めます。各項目の順は [rail_trace.c](src/rail_trace.c) の rail_report、フラグは [rail_model.h](src/rail_model.h) に定義しています。時刻はミリ秒、電圧はマイコンの VDD を mV で記録します。電池端子の電圧とは異なります。短い電圧降下を測れない場合があります。
- `radio meta` と `radio origin` はそれぞれ今回と直近の記録に対応する補足情報です。保存番号、PC と左手の最初の異常時刻、記録後最初の起動で読めたリセット情報と異常回数、異常種類に1を足した値（0 は不明）、起動を挟んだ回数、LF クロックで水晶以外または停止を見た印、USB 復帰時の割り込み状態を返します。ブートローダー通過後のリセット情報には以前のフラグが残ることもあります。
- タイマーと通常処理の経過は USB 電源を失ってから約12秒だけ計測します。通常の接続履歴はその後も記録します。電圧測定は ZMK の電池残量と同じ低優先度のキューで実行します。タイマー自体が止まることもあるため記録の中断だけで CPU 停止とは断定できません。設定用フラッシュは使いません。電源断、System OFF、ブートローダーの動作で RAM が失われる場合があります。

模擬試験は `python3 tests/radio_guard/run.py` で実行できます。

以下は作者の標準版の案内です。名前、標準配列、設定経路、コンボ枠数は個人版と異なります。**公開版のファームで上書きすると個人用の動作が失われます。**

<details>
<summary>作者の標準版の資料を表示</summary>

# BobTail Firmware

BobTail / BobTailESC / cool642tb-mini のファームウェアと、設定アプリ「TailTune」。

3機種とも同じファームです。書き込むファイルは `keyboard_R.uf2`（右手）・`keyboard_L.uf2`（左手）・
`settings_reset.uf2`（設定の初期化）です。USB の名前と Bluetooth の名前の初期値は「keyboard」で、
Bluetooth の名前は TailTune で機種ごとに変えます（キーボードに保存される）。
本家 ZMK（`config/west.yml` で固定したコミット）に、このリポジトリの設定モジュールを足して作っています。
ZMK 本体は書き換えていません。

## 購入者の方へ

- **設定アプリ TailTune：** https://na-ka-no.github.io/BobTail-Firmware/
  （ページの「ファーム」タブから、ファームのダウンロードと書き込みもできます）
- **動作環境：** 動作を確認しているのは Windows の Chrome と Edge だけです。Mac ではまだ確かめていません。スマホ・タブレットのブラウザでは使えません。
  Firefox と Safari は、ブラウザから USB 機器とやり取りする仕組み（WebHID）がないため使えません。

### ファームは 2 種類あります

2026 年 12 月から、従来のファームからこの BobTail Firmware へ順番に切り替えています。
お届けする時期によって、どちらのファームが入っているかが異なります。

| | 従来のファーム | BobTail Firmware（このリポジトリ） |
|---|---|---|
| キーマップの変え方 | ZMK Studio・Keymap Editor・リポジトリの編集 | TailTune |
| Bluetooth の名前 | BobTail（BobTail・BobTailESC）／ cool642tb-mini | keyboard（TailTune で変えられる） |
| リポジトリ | [zmk-config-BobTail](https://github.com/na-ka-no/zmk-config-BobTail)・[config-cool642tb-mini](https://github.com/na-ka-no/config-cool642tb-mini) | このリポジトリ |

見分け方：右手を USB でつないで TailTune の「キーボードに接続」を押し、一覧にキーボードが出れば BobTail Firmware、出なければ従来のファームです。

### 移し方・元に戻し方

くわしい手順は note の記事にまとめています：
[BobTail シリーズのファームウェア：見分け方・新しいファームへの移し方・元に戻す方法](https://note.com/na__ka__no/n/nd1b707016b91)

1. PC の Bluetooth の設定で、今のキーボードを削除する。
2. 書き込みたい側を USB でつなぎ、リセットボタンをすばやく 2 回押す（ドライブが出てくる）。
3. 左右それぞれに、設定の初期化 → 右手用（または左手用）の順でファイルをコピーする。
4. PC とペアリングし直す。

- BobTail Firmware のファイル：TailTune の「ファーム」タブ、または [Releases](https://github.com/na-ka-no/BobTail-Firmware/releases)（前の版もここに残ります）
- 従来のファームのファイル：各リポジトリの `firmware` フォルダ（[BobTail・BobTailESC](https://github.com/na-ka-no/zmk-config-BobTail/tree/main/firmware)・[cool642tb-mini](https://github.com/na-ka-no/config-cool642tb-mini/tree/main/firmware)）

### 不具合・要望

TailTune の「不具合・要望」ボタン、またはこのリポジトリの [Issues](https://github.com/na-ka-no/BobTail-Firmware/issues) から送れます（GitHub のアカウントが必要です）。
GitHub を使っていない方は、BOOTH のメッセージか X（[@na__ka__no](https://x.com/na__ka__no)）へどうぞ。

## 構成

| 場所 | 内容 |
|---|---|
| `config/` | キーマップ、シールド（配線・センサー）の定義、`west.yml` |
| `src/` | 設定モジュール（TailTune から変えられる設定、コンボ、長押し、マクロ、JIS 変換など） |
| `drivers/battery/` | 電池残量の計算のしかたを変えられる電池ドライバ（左右で使用） |
| `drivers/sensor/` | ホイール（エンコーダー）の省電力の読み取り（左手で使用） |
| `dts/bindings/` | 設定モジュールで使う devicetree の定義 |
| `tests/` | 設定モジュールの試験（ZMK のシミュレーターで実行。`tests/README.md`） |
| `app/` | 設定アプリ TailTune（`TailTune.html`、1ファイルで動く）と、その作り方 |

トラックボールのドライバは別リポジトリ（`na-ka-no/zmk-pmw3610-driver` の `zephyr-4.1` ブランチ）。

## TailTune（設定アプリ）

公開しているページ（https://na-ka-no.github.io/BobTail-Firmware/ ）を Chrome か Edge で開き、
USB でも Bluetooth でも接続できます（WebHID）。変更はその場でキーボード（右手）に保存されます。
つないでいないときも、各タブの内容（ファームの既定値）を見られます。

| タブ | 変えられること |
|---|---|
| キーマップ | キーの割り当て（文字、日本語入力の切り替え、マウスのクリック・スクロール、ショートカット、音量、F13〜F24、レイヤー、Bluetooth など約 520 種類の一覧から。名前で探せる）、レイヤーの追加・削除・名前・順番、エンコーダー（ホイール）を上下に回したときの動作（レイヤーごと）、上下を逆に、1目盛りでくり返す回数、印刷（すべてのレイヤー・コンボ・マクロ）、ライブ表示（押しているキー・いまのレイヤー、キーテスト、ほかのアプリの上に出す小窓）、よく使うキー（押した回数の色分け。電源を切ると 0 に戻る）、キーごとの長押しの時間、キーのコピー・貼り付け（Ctrl + C / Ctrl + V）とキーへのリンク、自分のキーマップで練習（出てきたキーを押す。苦手なキーが多く出る） |
| 長押し | タップと長押しで動作が変わるキー（&mt / &lt）の、長押しとみなす時間・判定の方式など（既定は &mt 400 ms、&lt 200 ms）。キーごとの時間の一覧 |
| トラックボール | センサーの向き（90° ごと）、解像度（CPI）、PC に送る回数（毎秒 125／250 回）、速さ、加速、センサーの見え方（数値と画像）、賢い補正、休止させない、見え方が悪いときの動きを捨てる、小さな動きを無視、オートマウスレイヤー（使う・切り替えるレイヤー・戻るまでの時間・切り替わる動きの大きさ・戻り方：時間では戻らない／クリックで戻る／ほかのキーで戻る）、スクロールにするレイヤーと向き（縦と横／縦だけ／横だけ）、スクロールの細かさ・上下と左右の向き、精密モード（選んだレイヤーの間だけゆっくり動かす）、直線補正、ボールのモード（レイヤーごとにボールで矢印・ページ・音量・タブ・拡大・元に戻す・自分で決めたキーを送る） |
| コンボ | 同時押しの追加・変更・削除。出すものはキーマップと同じ一覧から選ぶ（既定はキーマップの `nakano,combos` ノード） |
| マクロ | 8 個まで、1 個 32 手順まで（タップ・押したまま・離す・待つ）。キーのほか、マウスのクリック・スクロール・ポインタの移動、レイヤーの切り替え、Bluetooth の接続先なども使える。キーマップで「マクロ」を割り当てて使う。実際にキーを打って記録することもできる |
| 特別なキー | タップダンス（1 回押し・2 回押し・3 回押し・長押しで動作が変わるキー。8 個まで。キーマップで「タップダンス」を割り当てる）、キーの置き換え（例：Shift + BackSpace → Delete。8 個まで）、ジェスチャー（キーを押したままボールを転がした向きで動作が変わる。4 個まで） |
| 入力・Mac | PC が JIS 配列のとき、キーマップどおりの記号が出るように変換。「日本語 ⇔ 英語」（半角/全角）のキーも PC の配列に合わせる。Mac / Windows の切り替え（Mac のとき Ctrl と ⌘ を入れ替える・Mac 用のレイヤーを重ねる。キーでも切り替えられる）、日本語入力をオン・オフするキー |
| Bluetooth | 接続先（0〜4）の状態の表示・切り替え・登録の削除・メモ、PC への送信出力、Bluetooth の名前（USB の名前は keyboard のまま）、左右のつながりを直す（左右のペアリングの記録を消してつなぎ直す。左手は USB でつないでブラウザから。設定の初期化のファームは不要）、名前が既定のままのときに見分けやすい名前をすすめる、送信出力が選んだ値になっていないときに知らせる |
| 電池 | 左右の残量の表示、あと何日もつかの見込みと電圧の減り方のグラフ（左手は、左手のファームも版数 17 以降が必要）、PC に知らせる残量（右手だけ／左右の少ないほう／左右の平均）、残量の計算のしかた、平均の回数、電源を入れたときの LED（左右とも） |
| 節電 | 休んでいる間だけ左右の通信を減らす（既定はオン、10 秒さわらないと減らす。5 秒〜10 分）、操作しないときのディープスリープ（既定は眠らない） |
| 節電の目安 | 電池の持ちに効く設定を集めて、それぞれの効き目と、左右の電池の予想日数・節約できる割合を計算で表示（実測ではない） |
| 保存・共有 | キーマップを含むすべての設定を 1 つのファイルに保存・復元、共有コード・リンクで渡す（入れる前に、変わるキーに青い点を付けて見せる）、最初の設定ガイド（PC の配列、Windows / Mac で Ctrl と ⌘ の入れ替え、ポインタの速さ）、すべて既定に戻す |
| （画面の右下・上） | 右下に元に戻す・やり直す（直前に変えたものの名前も出る。Ctrl + Z / Ctrl + Shift + Z。設定・キーマップ・キーごとの長押し・タップダンス・キーの置き換え・ボールのモード・ジェスチャー。コンボとマクロはまだ）、つないでいるキーボードのファームの版数（古いときは増える機能の数）。保存していないキーマップの変更があるときは、閉じる・切断する前に確かめる |
| ファーム | このページに入っている BobTail Firmware のダウンロードと書き込み方、ブラウザから書き込みモードのドライブへ直接書き込む（試作。Windows の Chrome・Edge で書き込めることを確認済み）、更新履歴 |
| （画面の上の「不具合・要望」） | 不具合の報告・要望を書いて、GitHub の Issues に送る（ブラウザ・OS・ファームの版数を自動で付ける。送るには GitHub のアカウントが必要。送った内容は公開される） |

- キーマップの読み書きは ZMK 本体の Studio の機能をそのまま使い、通信だけを設定用 HID に通しています（`src/studio_tunnel.c`）。
  公式の ZMK Studio（https://zmk.studio/）もこれまでどおり使えます。
  ただし ZMK 本体は、番号が 0x68〜0xDF のキー（F13〜F24、かな・英数・変換・無変換など）とマウスの移動・スクロールの割り当てを Studio から受け付けません。
  TailTune はその分だけ設定用の命令（`kmset`）で直接書きます。公式の ZMK Studio からは割り当てられません。
- 選べるキーを足すときは、`app/TailTune.html` の `id="keyList"` に 1 行足します（書き方はその上の説明）。キーマップ・コンボ・マクロで共通です。
- マクロで使える動作を足すときは、`config/boards/shields/Test/cool642tb-mini.dtsi` の `nkmacro` の `behaviors` の**最後**に足し
  （並び順がマクロの中身と一緒に保存されるため）、`app/TailTune.html` の `MACRO_DEVS` にも足します。
- あと何日もつかは、右手が左右の電圧と使った時間を記録し（`src/batlog.c`、記録のしかたは `src/batlog_logic.h`）、TailTune の `batPredict` が計算します。
  電池の種類ごとの「残り → 電圧」の曲線を何通りも当てはめ、合いぐあいで重みを付けて幅で出します。使い切った前の電池の記録があれば、それも曲線として使います。
  リチウムイオン（LiPo）は「残量の計算のしかた」で選んだときに計算します（右手のファームが版数 18 以降）。USB で充電して電圧が上がったら、数え直します。
- 休んでいる間だけ左右の通信を減らす処理は `src/link_rest.c`（右手だけで動く。設定 `pwr.link_rest`・`pwr.link_rest_s`）。「節電の目安」の計算は TailTune の `ecoCalc`。
- 電池と LED の設定は右手から左手へ送ります（`src/split_cfg.c`、内部用の behavior `nkcfg`）。
- ホイールを回した分は、右手が順番に出します（`src/enc_behavior.c`）。速く回したとき、スクロールはたまった分を 1 回にまとめて送り、
  ほかの動作は、回すのをやめて 0.1 秒たったら残りを捨てます（止めたあとに出続けないように）。
- Bluetooth でつなぐと、ブラウザの選ぶ画面に「Unknown Device (1D50:615E)」と出ます。Bluetooth の機器の名前を
  Windows がブラウザに渡さないためで、キーボード側では変えられません。

## ビルドと公開

GitHub に push すると、GitHub Actions（`.github/workflows/build.yml`）が次を行います。

1. build … ファーム（`keyboard_R` / `keyboard_L` / `settings_reset`。`build.yaml`）
2. settings-app … ファームを埋め込んだ TailTune（成果物「TailTune」）
3. pages … main への push のとき、TailTune を GitHub Pages に公開（リポジトリの Settings → Pages → Source を「GitHub Actions」にしておく）
4. release … `v` で始まるタグ（例：`v14`）を push したとき、または Actions の手動実行（Run workflow）で「release」に版の名前を入れたとき、ファーム 3 つと TailTune を GitHub の Releases に置く（前の版を残すため。名前は `src/nakano_cfg.h` の版数に合わせる）

手元でファームを埋め込むときは `python3 app/firmware/embed.py app/TailTune.html <uf2 のフォルダ> --out <出力>`。
リポジトリの `app/TailTune.html` にはファームは入っていません。
TailTune に埋め込んでいる ZMK Studio の公式クライアント（`@zmkfirmware/zmk-studio-ts-client`）は、
`app/studio-client/build.sh` で作り直せます。

## 注意

- キーマップに `zmk,combos` ノードを書かないこと（コンボが二重に動く）。既定のコンボは `nakano,combos` に書く。
- hold-tap（&mt / &lt や自分で作るもの）は compatible を `nakano,behavior-hold-tap` にする（キーマップの先頭を参照）。
  `zmk,behavior-hold-tap` が混ざるとビルドエラーで知らせる。
- ZMK を更新するときは、`config/west.yml` と `.github/workflows/build.yml` の両方を同じコミットにそろえ、`tests/run.sh` を流してから書き込むこと。
- `src/` の関数では、大きな変数（256 バイトを超えるもの）を `static` にする。起動時などのスタックは小さく、あふれるとファーム全体が止まる。
  超えるとビルドエラーで知らせる（`CMakeLists.txt`）。
- 異常終了したときは、止まったままにせず自動で起動し直す（`src/fatal_restart.c`）。起動のたびに 5 回続いたら、電池を使い切らないよう電源を切る。
- 版数（`src/nakano_cfg.h`）が 8 以下のファームは、コンボを保存すると次の起動から動かなくなる（9 で直した）。
  TailTune は 8 以下のファームにはコンボを書き込まず、ファームの更新を案内する。すでに動かなくなったものも、9 以降を右手に書き込めば設定を残したまま直る。

</details>
