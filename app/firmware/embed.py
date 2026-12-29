#!/usr/bin/env python3
"""
設定アプリ TailTune（TailTune.html）にファーム（.uf2）を埋め込み、ページからダウンロードできるようにする。

使い方:
  python3 app/firmware/embed.py <元の html> <.uf2 のあるフォルダ> --out <出力 html> [--commit <コミット>]

埋め込むのは keyboard_R / keyboard_L / settings_reset の .uf2（名前の一部が合えばよい）。
ファームの版数（設定アプリとの取り決めの版数）は src/nakano_cfg.h から読む。
キーマップ（config/cool642tb-mini.keymap）も入れる（つながっていないときの表示用）。
"""
import argparse, base64, datetime, json, pathlib, re, sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
START = '<!-- BEGIN firmware（生成物。app/firmware/embed.py で入れる） -->'
END = '<!-- END firmware -->'

KINDS = [  # (ファイル名に含まれる文字, 表示名, 説明)
    ('_R', '右手', 'キー入力・トラックボール・設定アプリとの通信を受け持つ側。ふだん更新するのはこちら。'),
    ('_L', '左手', 'エンコーダーのある側。左手のファームが変わったときだけ書き込みます。'),
    ('settings_reset', '設定の初期化', 'キーボードに保存された設定（ペアリング・キーマップ・この設定アプリの設定）をすべて消すためのファーム。書き込んだあと、もう一度右手（または左手）のファームを書き込みます。'),
]

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('html'); ap.add_argument('fwdir'); ap.add_argument('--out', required=True); ap.add_argument('--commit', default='')
    a = ap.parse_args()
    html = pathlib.Path(a.html).read_text(encoding='utf-8')
    if START not in html or END not in html:
        sys.exit('埋め込む場所の印が html にありません')
    m = re.search(r'#define NAKANO_CFG_PROTOCOL_VERSION (\d+)', (ROOT / 'src/nakano_cfg.h').read_text(encoding='utf-8'))
    files = []
    uf2s = sorted(pathlib.Path(a.fwdir).rglob('*.uf2'))
    for key, label, desc in KINDS:
        hit = [p for p in uf2s if key in p.name]
        if not hit:
            print(f'見つからない: {label}（{key}）', file=sys.stderr)
            continue
        p = hit[0]
        files.append({'name': p.name if key != 'settings_reset' else 'settings_reset.uf2', 'label': label, 'desc': desc,
                      'size': p.stat().st_size, 'b64': base64.b64encode(p.read_bytes()).decode()})
    data = {'built': datetime.datetime.now(datetime.timezone(datetime.timedelta(hours=9))).strftime('%Y-%m-%d %H:%M'),
            'commit': a.commit[:7], 'proto': int(m.group(1)) if m else 0, 'files': files}
    # つながっていないときに図で見せるためのキーマップ（ファームに入っているもの）
    km = ROOT / 'config/cool642tb-mini.keymap'
    if km.exists():
        data['keymap'] = km.read_text(encoding='utf-8')
    block = f'{START}\n<script id="fwdata" type="application/json">{json.dumps(data, ensure_ascii=False)}</script>\n{END}'
    head, rest = html.split(START, 1)
    _, tail = rest.split(END, 1)
    pathlib.Path(a.out).write_text(head + block + tail, encoding='utf-8')
    print(f'{a.out}: {len(files)} 個のファームを埋め込みました（版数 {data["proto"]}）')

if __name__ == '__main__':
    main()
