# バイブコード高速化 — C++ 実装要件 (引き継ぎ)

書く人: ユーザ。この文は「何を実装するか」だけを言う。実装の free さは残す。

## 現在の状態 (ビルド済み・動作確認済み)

| 部品 | 状態 |
|---|---|
| chain.hpp (文→==鎖、対偶検出) | 実装済み |
| webfetch: 鎖でヒット判定 / 対偶で全文読み | 実装済み |
| hexio.hpp (TSV の列を hex 化) | 実装済み |
| queries.rest / page_records/*.rest の IN/OUT と URL・タイトル検索 | 実装済み |
| site_tags.tsv の hex 化 | 実装済み |
| neodax circuit (曖昧行→gate、文法学習) | 実装済み |

## 残りの要件 (ここを実装する)

### R1. 鎖の永続化 (chains.tsv)
- webfetch が鎖を作るが、今はメモリの中だけ。**chains.tsv に落とす**。
- 形: `hex(語) \t hex(鎖) \t hex(出典URL)`。1 行 = 1 語 × 1 文の鎖。
- 書く場所: webfetch.cpp の context.hex を書いた直後。
- 読む側 (essay.cpp / think.cpp) は**全文でなく鎖を読む**。
  理解は essay に任せ、取り込みは鎖の重なりで絞る (読む前の絞り込み)。

### R2. タグでレイヤー分けしてから鎖で絞り込む (essay.cpp / think.cpp)
- 読みは 2 段のレイヤーで絞る。**先にタグ、次に鎖**。
- **第 1 レイヤー (タグ)**: 鎖にタグを付ける (`chain_tags.tsv`、hex 3 列:
  `hex(鎖) \t hex(タグ種) \t hex(値)`)。
  - タグ種 `語` : その鎖の文脈を提供できた検索語 (取れた実績がタグ。
    site_tags.tsv と同じ原理を鎖に効かせる)
  - タグ種 `文` : 鎖の種類 (定義 / 手順 / 比較 / 否定 を含む など)。
    鎖の形から neodax 側で付ける (not を含む鎖は `否定` など)
- **第 2 レイヤー (鎖)**: 同じタグの鎖の中だけで `chain_overlap` >= 3 の
  行だけ本文を読む。タグが合わない鎖の本文は読まない。
- タグの絞り込みはデータ (TSV の列) で行い、本文走査の前に終わらせる
  (読む前のオーバーヘッドを増やさない)。
- essay と think は同じ `chain_tags.tsv` を読む (表は 1 か所)。

### R3. 語ごとの直列処理 (webfetch.cpp / loop.cpp)
- webfetch は queries.rest の語を記載順に 1 件ずつ処理する。
- loop.cpp は loop_plan.txt のコマンドを記載順に 1 つずつ完了まで実行する。
- 共有ファイルの書き込み順を固定し、essay → webfetch → logscan → essay の
  入出力が次の段へ渡るようにする。時間予算は既存の killtime を使う。

### R4. 対偶の深読みは次の巡に回す (webfetch.cpp)
- 対偶が出て全文を読み直す処理は今は同巡で走る。これを
  **frontier.tsv に `深` 状態の行として書いて次の巡に回す**。
- 同巡でやるのは鎖判定まで。全文読みは予算の残りがあるときだけ。
- `frontier_urls("深")` を次の巡の最初に読むのは既存の `残` と同じ経路。

### R5. neodax circuit: 文法の統計で wire を張る (nx_tplcpp.cpp)
- 今は「前提」の直後 1 語だけを wire にする。grammar.tsv の出現数を
  使って、**よく出る先頭語の行同士を自動で wire** にする。
  - 前提の語が行内に見つからないとき、既出 gate の名前との鎖の重なり
    >= 2 なら、その gate を前提とみなす (名前は曖昧でも語で繋ぐ)。
- grammar.tsv は hex なので比較前に decode (`nx_hex_enc` と対の decoder)。

## 編集するファイル

| ファイル | 触る場所 | 要件 |
|---|---|---|
| kotoba-explore-llm/webfetch.cpp | context 書き込み直後 (:1362 付近) / main の語ループ (:1160 付近) / crawl の hit 判定後 (:860 付近) | R1 R3 R4 |
| kotoba-explore-llm/webfetch.cpp | 鎖にタグを付ける行 (語タグ = 取れた実績。R1 と同じ場所で足せる) | R2 (タグ側) |
| kotoba-explore-llm/essay.cpp | context 読み込み段 (最初の読みの前) | R2 |
| kotoba-explore-llm/think.cpp | 同上 (タグ→鎖の 2 段絞り込みを共用) | R2 |
| src/integration/plan/nx_tplcpp.cpp | nx_circuit_grammar の後半 (前提解決) | R5 |
| src/integration/plan/nx_vibe_wf.cpp | 表の 1 行 (版を上げたら) | R5 |

## 掛かってはいけない制約

- 1 巡 (loop 1 回) は **3 秒以内** (killtime)。策定は早く、深読みは次の巡へ。
- 行の構造は 1 行 1 単位。列は hex で足す (TAB・改行を含めて壊さない)。
- 実行経路は増やさない。読む側の変更は「既存の解釈器が読むデータの形」
  を足すだけで、新しい実行器を作らない。
- 消しても実行経路が残る形: 鎖・grammar・対偶はすべて追記の TSV。

## 確認の仕方 (実装後に回す)

```sh
cd kotoba-explore-llm && make
mkdir -p /tmp/vc && cd /tmp/vc
cp ../../Downloads/neodax-fork-undergoing/kotoba-explore-llm/{webfetch,essay,think,search_sites.tsv,reference_sites.tsv} .
printf 'SEARCH 二分探索\n###\nSEARCH セグメント木\n###\n' > queries.rest   # 記載順に処理
time ../../Downloads/neodax-fork-undergoing/kotoba-explore-llm/webfetch --scan
# → queries.rest の順序どおりに処理されれば R3 成功
# → chains.tsv に hex の行が出ていれば R1 成功

cd neodax-fork-undergoing
./bin/neodax-ui vibe --spec /tmp/loose_spec.txt --workflow circuit
# → wire が文法統計で増えていれば R5 成功
```
