#!/bin/sh
# ZMK Studio の公式クライアントを1ファイルにまとめ、TailTune.html の埋め込み部分を置き換える。
# 使い方: cd app/studio-client && ./build.sh
set -e
cd "$(dirname "$0")"
[ -d node_modules ] || npm install --ignore-scripts
npx esbuild entry.js --bundle --minify --format=iife --global-name=ZmkStudio --outfile=studio-client.js
python3 - <<'PY'
import re
html = open('../TailTune.html', encoding='utf-8').read()
bundle = open('studio-client.js', encoding='utf-8').read().replace('</script', '<\\/script')
start = '<!-- BEGIN studio-client（生成物。studio-client/build.sh で作り直す） -->'
end = '<!-- END studio-client -->'
head, rest = html.split(start, 1)
_, tail = rest.split(end, 1)
note = ('<script>\n/* @zmkfirmware/zmk-studio-ts-client 0.0.18 (MIT, ZMK Project), protobufjs (BSD-3-Clause), '
        'async-mutex (MIT) をまとめたもの */\n')
open('../TailTune.html', 'w', encoding='utf-8').write(head + start + '\n' + note + bundle + '\n</script>\n' + end + tail)
PY
echo done
