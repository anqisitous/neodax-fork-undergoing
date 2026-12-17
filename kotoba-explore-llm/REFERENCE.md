# REFERENCE.md — コード用 reference のリストと運び方

コードを書くときに調べる先のまとめ。**本体は `reference_sites.tsv` (データ)**。
このファイルは読み物。忘れてよく、webfetch が TSV を読む。

## サイト一覧 (webfetch がこの順で試す)

| サイト | 何の reference か |
|---|---|
| cpprefjp | C++ のコード例。日本語 |
| cppreference | C++ 標準の仕様 |
| stackoverflow | 実装の Q&A (詰まった所の先行例) |
| qiita | 実装例。日本語 |
| mdn | Web (JS/DOM) の仕様 |
| datatracker (RFC) | プロトコルの仕様 |
| man7 | OS (Linux) の仕様 |

## 運び方 (実行経路は増やさない)

- `reference_sites.tsv` に 1 行足すだけで webfetch の検索源に入る
  (判定は ok 扱いで probe しない)。検索源は**並列に**走るので、
  追加しても遅くならない
- 文脈が取れたサイトのホストには、その語のタグが `site_tags.tsv` に付き、
  reference サイトから取れたことは `ホスト \t reference \t タグ` の 1 行でも
  残る。次の語の順位づけでは実績タグの重なるホストが盛られる
- neodax 側で調べるときも同じ 2 つのデータ (`reference_sites.tsv` の語の
  当てはめと `site_tags.tsv` の実績) を読むだけ。新しい実行器は作らない
