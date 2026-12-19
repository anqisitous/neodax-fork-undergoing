# jump — ジャンプ率と操作のやりづらさを実例 HTML から測る

実例の HTML を読み、(1) 文字サイズの落差 (ジャンプ率) を測って SVG にし、
(2) 推定レイアウト上でポインタ操作を再現して「やりづらい」箇所を判定する。
**データはすべて hex 列** (hexio.hpp。TSV の生の列は使わない)。

```sh
make jump
./jump scan page.html --url https://example/ --out samples.hex --svg jump.svg \
    --ux ux_friction.hex --layout-svg ux.svg --model jump_model.hex
./jump learn samples.hex jump_model.hex   # 実例を足すたびに学習し直す
./jump dump  samples.hex                  # hex を読める形に戻す
```

取得は既存の webfetch (browser.mm) が落とした HTML をそのまま渡す。jump 自体は
ネットワークを使わない。

## ジャンプ率
最大の文字サイズ ÷ 本文の文字サイズ (本文 = 文字数が最多のサイズ)。
低 < 1.5 (落ち着き・読み物) / 中 < 2.5 / 高 >= 2.5 (活発・目を引く)。
`--model` を付けると、学習した実例の四分位のどこにあるかを出す。

## 操作シミュレーション
最初の見出しを読み始めとして、リンク・ボタン・入力を DOM 順にポインタで辿る。
移動時間はフィッツの法則 `T = 0.1 + 0.15·log2(D/W + 1)`。付くフラグは次の 4 つ。

| フラグ | 条件 |
|---|---|
| 小さい | 短辺 24px 未満 |
| 密 | 隣の操作対象との隙間 8px 未満 |
| 遠い | 移動時間 1.0s 超 |
| 文字小 | 本文の 85% 未満 |
| 主操作が折り返しの下 | 最初のボタン/primary が y>700px |

フラグ 2 つ以上、または主操作が折り返しの下なら `now` (すぐ出す対象)。

## hex 列
- samples.hex: url / 本文px / 最大px / 最小px / ジャンプ率 / 文字数 / 帯 / 忠実度
- jump_model.hex: 統計名 / n / p25 / 中央 / p75 / 最小 / 最大 (ratio と body)
- ux_friction.hex: url / 番号 / タグ / ラベル / x / y / w / h / 移動s / フラグ / now|- / 忠実度

## 既知の差 (後で直す。忠実度列は est)
レイアウトは実エンジンではなく推定。ビューポート幅固定 (既定 800)、マージン簡略、
文字幅は全角 1.0em・半角 0.55em の係数、画像サイズ不明、`@media` と疑似クラスは無視、
子孫セレクタは末尾の複合セレクタだけで照合する。次は gui/model の
nx_emulator の Widget (実ビューの矩形) に差し替えて、推定を実測に置き換える。
