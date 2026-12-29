// 残り日数の予測（app/TailTune.html の batPredict）を、作りものの電池で試す：node tests/batlog/predict.mjs
import fs from 'node:fs'; import path from 'node:path'; import { fileURLToPath } from 'node:url';
const file = process.argv[2] ?? path.join(path.dirname(fileURLToPath(import.meta.url)), '../../app/TailTune.html');
const text = fs.readFileSync(file, 'utf8'), i = text.indexOf('const batPredict'), j = text.indexOf('\n})();', i); if (i < 0) throw new Error('batPredict がない');
const batPredict = new Function(text.slice(i, j + 6) + '; return batPredict;')();
let seed = 12345; const rnd = () => { seed = seed + 0x6D2B79F5 | 0; let t = Math.imul(seed ^ seed >>> 15, 1 | seed); t = t + Math.imul(t ^ t >>> 7, 61 | t) ^ t; return ((t ^ t >>> 14) >>> 0) / 4294967296; }, gauss = () => Math.sqrt(-2 * Math.log(rnd() + 1e-12)) * Math.cos(6.283185 * rnd());
// 本物役の電池。予測に使う式とは別の作りで、種類ごとに 3 通り（表の点を結んだもの／なめらかな式／分数の式）。1 本ごとに高さ・曲がり方・気温の影響も変える
const line = pts => x => { let j = pts.length - 2; while (j > 0 && pts[j][1] < x) j--; const [v1, x1] = pts[j], [v2, x2] = pts[j + 1]; return v2 + (v1 - v2) * (x - x2) / (x1 - x2); };
const NI = [line([[1430, 1], [1350, .94], [1300, .83], [1250, .29], [1200, .13], [1150, .077], [1100, .046], [1050, .02], [1000, .004], [900, 0]]), // Analog Devices の表（0.1C、20 ℃）
  x => 1255 + 45 * (x - .5) + 60 * Math.exp((x - 1) / .06) - 130 * Math.exp(-x / .055) - 200 * Math.exp(-x / .012),
  x => 1310 + 60 * x ** 3 - 2.6 / (x + .0072) - 30 * (1 - x)];
const AL = [line([[1610, 1], [1550, .97], [1500, .92], [1450, .82], [1400, .70], [1350, .58], [1300, .46], [1250, .34], [1200, .23], [1150, .15], [1100, .10], [1050, .065], [1000, .04], [900, 0]]), // 目安
  x => 1180 + 330 * x ** .85 + 60 * Math.exp((x - 1) / .05) - 260 * Math.exp(-x / .06),
  x => 1235 + 340 * x * (1.2 - .2 * x) - 4 / (x + .013)];
let made = 0; function battery(kind, T, full = true) {
  const f = (kind === 2 ? AL : NI)[made++ % 3], sh = gauss() * 12, g = Math.exp(gauss() * .12), x0 = full ? 1 - rnd() * .06 : .4 + rnd() * .4, day = 2 + rnd() * 6, slow = 4 + rnd() * 8, ph = rnd() * 6;
  const v = t => 2 * (f(Math.max(0, x0 - t / T) ** g) + sh) + day * Math.sin(t / 24 * 6.283 + ph) + slow * Math.sin(t / 700 * 6.283 + ph);
  let end = 1; while (v(end) > 1950 && end < T * 1.1) end += 1; return { v, end };
}
// ファームと同じ記録のしかた（48 個まで。いっぱいになったら半分にまとめる）
function record(b, upto) { let s = [], step = 1, t = 0; while (t + step <= upto) { let m = 0; for (let k = 0; k < 6; k++) m += b.v(t + step * (k + .5) / 6) + gauss() * 2; s.push({ t: t + step / 2, mv: Math.round(m / 6) }); t += step; if (s.length === 48) { s = Array.from({ length: 24 }, (_, i) => ({ t: (s[2 * i].t + s[2 * i + 1].t) / 2, mv: Math.round((s[2 * i].mv + s[2 * i + 1].mv) / 2) })); step *= 2; } } return { s }; }
const N = +(process.argv[3] ?? 40); let bad = 0; const show = [], pc = x => Math.round(x * 100) + '%';
for (const [name, kind, setKind, full, withPrev] of [['充電式、1 本目、種類は自動', 1, 0, true, false], ['充電式、1 本目、種類を選んだ', 1, 1, true, false], ['充電式、2 本目', 1, 0, true, true], ['充電式、途中まで使った電池', 1, 0, false, false], ['アルカリ、1 本目、種類は自動', 2, 0, true, false], ['アルカリ、2 本目', 2, 0, true, true]]) {
  const all = { n: 0, hit: 0, late: 0 }, rows = [];
  for (const part of [.05, .15, .25, .35, .45, .55, .65, .75, .85, .95]) { // 使い始めから終わりまで、まんべんなく
    let n = 0, hit = 0, late = 0; const err = [], width = [];
    for (let k = 0; k < N; k++) {
      const T = (kind === 2 ? 1900 : 1300) * Math.exp(gauss() * .4), b = battery(kind, T, full), now = Math.max(30, b.end * part), left = b.end - now; let prev = null; if (left <= 0) continue;
      if (withPrev) { made--; const p = battery(kind, T * Math.exp(gauss() * .1)); prev = { ...record(p, p.end - 1), life: p.end }; }
      const log = record(b, now); log.s.push({ t: now, mv: Math.round(b.v(now) + gauss() * 3) }); // 最後の 1 つは、いま測った電圧
      const r = batPredict({ log, prev, now, kind: setKind }); if (!r.ready) continue; n++;
      hit += left >= r.lo && left <= r.hi; late += r.lo > left; err.push(Math.abs(r.mid - left) / left); width.push(r.hi / Math.max(1, r.lo));
    }
    err.sort((a, b) => a - b); width.sort((a, b) => a - b); all.n += n; all.hit += hit; all.late += late;
    rows.push(`   ${pc(part)} 使った時点：幅に入った ${pc(hit / n)}、長く言いすぎ ${pc(late / n)}、真ん中の値のずれ ${pc(err[n >> 1])}、幅（上÷下） ${width[n >> 1].toFixed(1)}`);
  }
  const h = all.hit / all.n, l = all.late / all.n, need = full ? .75 : .65, most = full ? .15 : .25, ng = h < need || l > most; bad += ng; // 途中まで使った電池は、当たりにくいのを承知のうえで少しゆるめる
  show.push(`${ng ? 'NG' : 'OK'} ${name}：平均で、幅に入った ${pc(h)}、長く言いすぎ ${pc(l)}`, ...rows);
}
// リチウムイオン。予測に使う表とは別の 3 通りの形にし、容量・充電の終わり・気温の影響も 1 本ごとに変える
{
  const LI = [line([[4200, 1], [4060, .9], [3980, .8], [3920, .7], [3870, .6], [3820, .5], [3790, .4], [3770, .3], [3740, .2], [3680, .1], [3450, .05], [3000, 0]]), // よくある別の表
    x => 3690 + 420 * x ** 1.6 + 70 * Math.exp((x - 1) / .08) - 380 * Math.exp(-x / .035), // なめらかな式
    x => 3760 + 90 * x + 330 * Math.max(0, x - .5) ** 1.15 * 2 - 12 / (x + .02)]; // 分数の式
  let k3 = 0; const cell = (T, x0) => { const f = LI[k3 % 3], sh = gauss() * 8, day = 1 + rnd() * 4, ph = rnd() * 6, v = t => f(Math.max(0, x0 - t / T)) + sh + day * Math.sin(t / 24 * 6.283 + ph); let end = 1; while (v(end) > 3450 && end < T * 1.1) end++; return { v, end }; };
  for (const [name, full, before] of [['リチウムイオン、満充電から', true, 0], ['リチウムイオン、途中までの充電', false, 0], ['リチウムイオン、充電する前の記録あり', true, 1], ['リチウムイオン、記録あり・途中までの充電', false, 1]]) {
    const all = { n: 0, hit: 0, late: 0 }, rows = [];
    for (const part of [.02, .1, .25, .4, .55, .7, .85, .95]) {
      let n = 0, hit = 0, late = 0; const err = [], width = [];
      for (let k = 0; k < N; k++, k3++) {
        const T = 1000 * Math.exp(gauss() * .8), b = cell(T, full ? 1 - rnd() * .04 : .35 + rnd() * .5), now = Math.max(before ? 4 : 30, b.end * part), left = b.end - now; if (left <= 1) continue;
        let prev = null; if (before) { const T2 = T * Math.exp(gauss() * .1), p = cell(T2, 1 - rnd() * .3); prev = record(p, Math.max(20, p.end * (.4 + rnd() * .5))); }
        const log = record(b, now); log.s.push({ t: now, mv: Math.round(b.v(now) + gauss() * 3) }); const r = batPredict({ log, prev, now, kind: 4, cut: 3450, typical: 900 }); if (!r.ready) continue; n++;
        hit += left >= r.lo && left <= r.hi; late += r.lo > left; err.push(Math.abs(r.mid - left) / left); width.push(r.hi / Math.max(1, r.lo));
      }
      err.sort((a, b) => a - b); width.sort((a, b) => a - b); all.n += n; all.hit += hit; all.late += late;
      rows.push(`   ${pc(part)} 使った時点：幅に入った ${pc(hit / n)}、長く言いすぎ ${pc(late / n)}、真ん中の値のずれ ${pc(err[n >> 1])}、幅（上÷下） ${width[n >> 1].toFixed(1)}`);
    }
    const h = all.hit / all.n, l = all.late / all.n, ng = h < .75 || l > .15; bad += ng; show.push(`${ng ? 'NG' : 'OK'} ${name}：平均で、幅に入った ${pc(h)}、長く言いすぎ ${pc(l)}`, ...rows);
  }
}
console.log(show.join('\n')); console.log('NG', bad); process.exitCode = bad ? 1 : 0;
