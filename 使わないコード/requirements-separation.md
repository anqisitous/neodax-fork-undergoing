# 要求の分離メモ（ゴミ）

## 前回の試行と分けた点

- 前回: `jp_braces` / `--braces` の `{}`→`()` 展開、および `((` を `{` に圧縮する記法の試行。
- 今回: 通常の `()` ネストだけを対象に、意味解釈せずインデントで整形する `--nest`。
- 日本語・コード・回路の文は混ぜず、各行を独立処理する。
- 閉じ忘れ・余分な `)` はエラーとする。
- 既存の `--braces` / `jp_braces` は変更しない。

## 別系統として分けた点

- 失敗語の flow は `webfetch` → `failed.tsv` → `essay --failed` → `essay.txt`。
- 複数出典は同じ語で grouped し、DNS は有効な IPv4 だけを抽出する。
- この flow と `--nest` の括弧整形は共有しない。

## 実行フローで混ざっていた点

- `webfetch.cpp` が `std::system("./essay --failed")` を呼び、取得と生成を直結させていた。
- `essay.cpp` の `main` が `--nest`、`--failed`、`--to-cpp`/`--circuit`、`--braces`、`--kata`、`--explain`、通常の essay 生成を一つのディスパッチにまとめていた。
- 結果として、括弧整形・失敗語 essay・brace 展開・日本語→C++ 翻訳が同じバイナリとファイルに混在していた。
