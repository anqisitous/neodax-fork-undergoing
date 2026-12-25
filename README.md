# neodax-fork-undergoing

この README はプロジェクトの Presenter です。各機能の内部表現を全部読ませる代わりに、できること、入口、置き場所、次にたどれる場所を同じ見出しで提示します。

## このプロジェクトでできること

- アプリやデータの状態を観測し、事実をファイル・キー・アドレスに結びつけて記録する。
- 観測結果から問題、候補、実行手順を組み立て、適用前に確認する。
- Mach-O、ELF、PEなどのバイナリを解析し、命令、関数、参照、制御フローを調べる。
- ノードとリンクで手順を表し、前提、順序、分岐、循環、独立した作業を調べる。
- 日本語の要件から手順案を作り、案を比べ、採用したものを回路やC++へ渡す。
- Webページをブラウザで読み、リンクや検索入口をたどり、出典と取得情報を保存する。
- 論文を読み、要約、用語、出典、C++実装、適用範囲を別々のファイルとして提示する。
- 失敗や未達の理由を記録し、同じ条件の次の実行で判断材料として使う。
- 既存の仕組みを残しながら、新しい表現、コマンド、Presenterを横に追加する。

## まず触るコマンド

```sh
./bin/neodax-ui help
./bin/neodax-ui --selftest
./bin/neodax-ui seek "presenter" src --regex
./bin/neodax-ui advise --state "<leveldb>"
./bin/neodax-ui plan --state "<leveldb>"
```

ビルド入口は `bash gui/build.sh` です。生成物は `bin/neodax-ui` です。CLIの全コマンドと引数は `./bin/neodax-ui help` が現在の実装から出します。

### コマンドでできること

| 目的 | 主な入口 | できること |
|---|---|---|
| 観測 | `windows`, `tabs`, `keys`, `tab-keys`, `probe`, `dump`, `threads` | 画面、タブ、永続状態、キー、チャットの現状を読む |
| 探索 | `seek`, `asar`, `search`, `readtree`, `ui-scan`, `ui-flow` | ソース、asar、記録、Webの文脈、画面操作の手がかりを探す |
| 判定と計画 | `advise`, `plan`, `case`, `splice`, `delta`, `layers`, `baro` | 観測を分類し、問題、差分、順序、分岐を示す |
| ノード編集 | `node-new`, `node-set`, `node-link`, `node-rm` | 手順や資産をノードとリンクで追加・変更・接続する |
| 要件から手順 | `vibe`, `norm`, `node`, `oblige`, `cmd` | 日本語や指定形式を正規化し、案や実行手順へつなぐ |
| 修復 | `fix`, `repair`, `clean`, `delete`, `apply`, `heal`, `layout` | 状態を修復し、必要に応じてプレビュー、適用、再観測を行う |
| 保存と再利用 | `project`, `remind`, `strategy-memory`, `recipe`, `recipe-show`, `recipe-run` | 分析、原理、分岐結果、再実行可能な手順を記録する |
| バイナリ解析 | `pe`, `spec`, `gen`, `pipeline`, `trace`, `cut`, `exits` | 実行ファイルや解析フローを調べ、デコーダや検査手順を作る |
| 表示と操作 | `view`, `capture`, `display`, `gridui`, `desk-dump`, `steer` | ファイルや画面を読み、撮影し、表示・操作する |
| 案件化 | `case`, `best`, `app-analyze`, `project`, `webapp` | 対象ごとの調査、手順、結果を組み立てて保存する |

多くのコマンドは `--show` や `--dry-run` で結果を先に見られます。永続状態やアプリへ変更を反映する操作は、`--apply` や `--live` などの指定で行います。

## フォルダの案内

| 場所 | できること |
|---|---|
| `bin/` | ビルド済みのGUI・CLI入口を置く |
| `gui/` | macOSのGUI、画面表示、アプリとの接続を扱う |
| `src/` | NeoDAXの解析器とfork側の統合機能を置く |
| `src/integration/plan/` | 観測、計画、ノード、回路、vibe、Presenterなどの統合部品を置く |
| `src/integration/track/` | 検索や追跡など、解析器の基礎部品を置く |
| `src/templates/` | ノード、spec、C++の手順テンプレートを置く |
| `src/templates/algo/papers/` | 論文ごとに要約・用語・出典・コード・検証を分けて置く |
| `analysis/` | 実対象の解析結果や調査素材を置く |
| `scripts/` | ビルドやGitHub認証などの補助手順を置く |
| `js/` | JavaScript APIとNode.js連携を置く |
| `kotoba-explore-llm/` | Web取得、語句調査、essay作成、ブラウザ実行の実験系を置く |
| `使わないコード/` | 今は使わないコードや退避物を元の階層を保って置く |

### 論文バンドルの例

`src/templates/algo/papers/arxiv/2612.03886/` は本文を軽く読めるように分割した例です。

- `README.md`: バンドルの案内
- `essay.md`: 論文の短い要約
- `source/paper.md`: 出典
- `terms/glossary.md`: 用語説明
- `cpp/report_and_run.cpp`: C++実装
- `validation/implementation.md`: 実装範囲と検証記録
- `flow/neodax.md`: Neodaxへ渡した要件と選んだ流れ

旧位置の `src/templates/algo/report_and_run.cpp` は新しいC++ファイルをincludeします。

## 設計の見取り図

### 観測から更新まで

プロジェクトは、状態を読む、差分を作る、試す、結果を確かめる、知識として残す、という反復を組めます。

1. **観測** — ファイル、アプリ状態、リンク、ログから現在の事実を取る。
2. **表現** — 事実をノード、回路、spec、表、または文として表す。
3. **候補** — 目的に合わせて手順や修正案を作り、複数案を並べる。
4. **実行** — 小さい範囲を試し、適用するか次の段へ渡す。
5. **比較** — 実行後の状態と期待との差、未達理由、残った問題を調べる。
6. **再帰** — 差分を新しい入力として次の計画を作る。進展がなければ別案へ切り替える。
7. **保存** — 成功・失敗・選択理由を後の実行で参照できる形に残す。

この反復はNewton法のように、現在値から誤差を見積もり、修正を加え、再観測して収束へ進む考え方を使えます。観測できる小さな差分を積み重ね、保存したチェックポイントやrecipeから途中を再開する流れも組めます。

### node、circuit、annulus

- **node** は手順、状態、目的、前提を個別に読み、明示的なリンクでつなぐ。
- **circuit** は段、gate、幅、順序、依存、分岐を回路として扱う。
- **annulus / ring** はグラフのまとまり、循環、接続可能性、順序を扱う。
- それぞれは自分の内部表現で判断し、共通に必要な結果だけを外へ出せる。
- ノード分岐とcircuit分岐は独立して記述でき、互いの詳細を知らないまま同じ要件を扱える。
- `nx_ring.hpp`, `nx_ring_bridge.hpp`, `nx_ring_meta.hpp` は回路グラフ、既存テンプレートとの変換、番号と種類の対応を扱う。

### PresenterとしてのREADMEと分岐

READMEは分岐の実装を一つに潰さず、利用者が比較できる共通項目を提示します。分岐のPresenterにも同じ考え方を使えます。

| Presenterが見せる項目 | 使い道 |
|---|---|
| 目的と対象 | 何を達成しようとしているかをそろえる |
| 提案した手順 | 各分岐が選んだ方法を比べる |
| 根拠と出典 | 事実、ファイル、ページ、ログへ戻る |
| 前提と適用範囲 | どの条件なら使えるかを判断する |
| 未達・残課題 | まだ確かめていないことを次の段へ渡す |
| 次の操作 | 採用、修正、別案、再実行を選ぶ |

Presenterは分岐の内部状態を共有する場所ではなく、外から読める結果をそろえる境界として使えます。`nx_presenter.hpp` は新しい式形式を従来のspec行へ提示する変換器です。テンプレートの `paper_to_cpp.node`、`paper_to_cpp.spec`、`paper_to_cpp.cpp` はnode側とcircuit側を別々に書き、Presenter結果を集める形を示します。

## 変更の進め方として使えること

- 要件を短い文に分け、それぞれに担当するファイルやノードを対応させる。
- 既存の分岐を消さず、別案や新しいPresenterを横に置いて比較する。
- 前提、依存、出典、適用範囲を結果に添える。
- 変更前の観測を残し、変更後の差分を同じ観測軸で読む。
- 実行が失敗したらログと未達理由を保存し、別の方法を試す。
- 回路やコードの一部をテンプレート化し、別案件で再利用する。
- 用語や知識を記録し、次の読みで既知語を飛ばして未知語へ進む。
- 有効なコードと未使用コードを同じフォルダ構造で見比べ、切り替え可能にする。
- 成功条件に近づいたかを再帰的に評価し、収束したら止める。

## 検索と変更の約束

- リポジトリ内の文字検索には `./bin/neodax-ui seek` を使う。
- 変更はまず観測と計画にし、差分や対象を確かめてから適用する。
- 使わないコードは削除せず、必要な階層を保って `使わないコード/` に置ける。
- 新しい部品は既存の呼び出し側が読める入口を持たせ、必要なら旧入口からincludeまたは変換でつなぐ。
- 作業の結果は出力ファイル、ログ、recipe、Presenterのいずれかで追えるようにする。

## commitとpush

`scripts/github.sh` は指定した変更をaddし、commitして、現在のブランチをpushします。

```sh
# READMEだけをcommitしてpush
bash scripts/github.sh "READMEをPresenterとして整理" README.md

# 指定したファイルをまとめてcommitしてpush
bash scripts/github.sh "変更の説明" path/to/file1 path/to/file2

# メッセージを省略して、指定したファイルをcommitしてpush
bash scripts/github.sh path/to/file1 path/to/file2

# cloneを合図にして、1つ目をメッセージ、残りを対象ファイルにする
bash scripts/github.sh clone "変更の説明" path/to/file1 path/to/file2

# 作業ツリー全体をcommitしてpush
bash scripts/github.sh "変更の説明"

# URLを指定してclone
bash scripts/github.sh clone https://github.com/owner/repository.git
```

メッセージの後にパスを渡すとそのパスだけを扱います。先頭引数が既存または追跡済みのパスなら、全引数をパスとみなしメッセージは `提出` になります。先頭が `clone` で次がURLならcloneし、URLでなければ次の引数をcommitメッセージとして扱います。パスもメッセージも省略すると `git add -A` で全変更を対象にします。指定したパスが見つからない場合は停止します。スクリプトは `git push origin HEAD` を実行するため、現在のブランチがpush先です。GitHub資格情報が見つからない場合は、ユーザー名とPATを対話入力して資格情報ストアに保存します。

## 詳しく読む場所

- [NeoDAXコマンド一覧](CLI_REFERENCE.md)
- [統合計画](src/integration/plan/THE2_PLAN.md)
- [日本語ガイド](README_JA.md)
- [上流プロジェクトの概要](README_UPSTREAM.md)
- [論文バンドル例](src/templates/algo/papers/arxiv/2612.03886/README.md)
