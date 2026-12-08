# the2 の計画 — どの既存実装と通信するか

the2 を新規に書くとき、**どの関数を呼ぶか**を先に決める。
決めずに書くと、同じことを別に実装して食い違う (このリポジトリで何度も起きた)。
ここでは「呼ぶ / 呼ばない / 未決」を分けて置く。

既存の the1 (`nx_vibe_code`) は**呼ばない**。the1 は触らない。
the2 は the1 の内側の関数 (`NxVibePlan::best` / `vibe_solve` / `permute`)
を再利用しない。the2 が別の構造で解くため。

## 0. 三つは別物 (ここを混ぜない)

| 名前 | 何をするか | 状態を書くか | 実装の置き場 |
|---|---|---|---|
| `nx_ui_node_*` (ミニマル) | ノードを 1 つ作る/消す/結ぶ | **書く** | `nx_ui.cpp` (既存) |
| `advise` 系 | 観測して判定する | 書かない | `nx_advisor.cpp` (既存) |
| ワークフロー (the1/the2) | 分析手法そのもの。差し替え可能 | 書かない | `nx_vibe_wf*` (新規) |

ミニマルなコマンドは「1 回で 1 つのことしかしない」。
advise は「見て言うだけ」。ワークフローは「どの分析手法を使うか」で、
**同じコマンドでも中身が別実装に切り替わる**。この 3 つを 1 つのコマンドに
まとめると、書き込みと観測が混ざって食い違う。

## 0.1 まとめ方と置き場

コードも資産も、**種類ではなく「使う側」でまとめる**。
ここはスペシフィックな場所なので、抽象化ではなく**対応**で束ねる。

- 分ける軸は「何をするか」ではなく「誰が使うか」。1 つのまとまり = 1 つの使う側。
- **場所をまたぐ資産を、片方の場所に置かない。** gui/ と src/ の両方に
  関わるものは片方の中に入れず、共通の場所 (`notes/`) に置いて対応で結ぶ。
- 似た資産が複数の場所にあるとき、同じところへ寄せない。寄せると出どころが
  消えて、どちらの話か分からなくなる。
- 同じ内容を 2 つ書かない。表が 1 つあれば配る (実装を増やさない)。

## 1. 多態性とバージョン管理 (分析手法の差し替え)

```c
// nx_vibe_wf.h — 分析手法は「名前 + 版 + 関数表」で持つ。if 連鎖にしない。
typedef struct {
    const char *name;        /* "the1" / "the2" */
    int         version;     /* 手法の版。同じ名前でも版が上がれば別物 */
    nx_vibe_analyze_fn analyze;  /* 実装。資料でも入口はこれ */
    const char *path;        /* 資料の在り処 (NULL なら実装そのもの) */
    const char *note;        /* 何が違うか (表示用) */
} nx_vibe_wf_ent_t;
```

- 名前の判定は `nx_vibe_wf_find()` だけが持つ (既存の `nx_vibe_wf_parse()` は互換)。
- 版は**名前と独立**に持ち、`--workflow the2 --wf-version 2` のように選ぶ。
  版 0 はその名前の最新。同じ名前の版が 2 つあるとき、古い版は消さずに残す (戻せる)。
- 新しい手法を足すのは、表に 1 行足すだけ。呼ぶ側は変えない。

## 1.5 新ワークフローは「案 (アイデア)」で、ビルドと無関係

新しい手法はコードとして焼き込まない。**ビルドの外にある資料**として置き、
neodax が作る・判定する・取り込む、の 3 段で扱う。

```
vibe --spec req.txt --workflow the1 --draft  ~/.neodax/workflows/idea.wf
vibe --spec req.txt --workflow the1 --judge  ~/.neodax/workflows/idea.wf
vibe --spec req.txt --workflow the1 --adopt  ~/.neodax/workflows/idea.wf
vibe --workflow the1 --list
```

- **draft**: 要件の写しと、まだ作れない目的キーの段を並べた資料を書く。
  これは実装ではない。中身は spec と同じ言葉なので、人が直せる
  (エージェントが直すのもここ)。
- **judge**: 読めるか / 問題 (FINDING) が増えないか / 届く範囲
  (COVERAGE の made) が広がるか、を元と案で比べて判定する。
  取り込んでよいときだけ 0 を返す。
- **adopt**: judge が通ったときだけ、`<名前>.v<N>.wf` として
  `~/.neodax/workflows/` に置き、索引 `~/.neodax/workflows.tsv` に 1 行足す。
  次からは `--workflow <名前>` がその版を選ぶ (版 0 = 最新)。

案の先頭には `# base: <名前>` を書く。取り込み先の手法はこれで決まる
(資料の analyze は `nx_vibe_code_idea` で、base の関数に合わせて渡すだけ)。

## 1.6 fulfill の関数の対応はノードで書く

関数をノード、移譲先を辺にする。差分ではなく全体。
**種類 (呼ぶ/読む/書く) では分けない。使う側 1 つ = 1 まとまり。**

場所をまたぐ資産 (gui/ と src/) を 1 か所に寄せない。**それぞれの場所に書く。**
同じ関数が両方に出てきても、名前が同じなら読むときに 1 つに寄るので増えない。
同じファイルをもう一度使うなら、その都度その場所に書く (継承でまとめない)。

```
# gui/vibe.node            使う側: gui/neodax-ui.mm の vibe 分岐
node nx_vibe_wf_find    [1]選ぶ 名前と版で手法を決める
node kBuiltin
node nx_vibe_code
node nx_vibe_code_the2
node nx_vibe_code_idea
node nx_vibe_wf_draft
node nx_vibe_wf_judge
node nx_vibe_wf_adopt
link nx_vibe_wf_find    reads  kBuiltin
link nx_vibe_wf_find    calls  nx_vibe_code
link nx_vibe_wf_find    calls  nx_vibe_code_the2
link nx_vibe_wf_find    calls  nx_vibe_code_idea
link nx_vibe_wf_find    calls  nx_vibe_wf_draft
link nx_vibe_wf_find    calls  nx_vibe_wf_judge
link nx_vibe_wf_find    calls  nx_vibe_wf_adopt
```

```
# src/integration/plan/vibe.node   使う側: 分析そのもの
node kBuiltin              [表] 実装と資料の版を持つ
node nx_vibe_code          [2]組む 総当たり+幅探索
node nx_vibe_code_the2     [2]組む 依存の順
node nx_vibe_code_idea     [2]組む 案を base へ渡す
node nx_the2_wf_read_spec  [3]読む spec から nodes/goals/state
node nx_the2_wf_topo       [4]並べる 満たせる順
node nx_tplcpp_emit_cpp    [6]出す --out のときだけ C++
node nx_vibe_wf_draft      [7]案 資料を書く (ビルド外)
node nx_vibe_wf_judge      [8]判定 元と案を比べる (書かない)
node nx_vibe_wf_adopt      [9]取込 索引に足す
node nx_vibe_wf_idea_steps [新規] 案の # 以外を段にする
node nx_ui_node_new        [禁止] 書くのはミニマル
link nx_vibe_code          writes nx_tplcpp_emit_cpp
link nx_vibe_code_the2     calls  nx_the2_wf_read_spec
link nx_vibe_code_the2     calls  nx_the2_wf_topo
link nx_vibe_code_the2     writes nx_tplcpp_emit_cpp
link nx_vibe_code_idea     calls  nx_vibe_code
link nx_vibe_code_idea     calls  nx_vibe_code_the2
link nx_vibe_wf_judge      calls  nx_vibe_code_the2
link nx_vibe_wf_judge      never  nx_ui_node_new
link nx_vibe_wf_adopt      calls  nx_vibe_wf_judge
link nx_vibe_wf_adopt      never  nx_ui_node_new
```

- **端点は名前で全体から解決する。** 片方にしか書いていない関数は、`node 名前;`
  だけの行 (ラベル無し) で外部として宣言する。これが継承の代わり。
- **同名は 1 つに寄る** (`nx_tplcpp.cpp:325`)。2 つの断片を同時に読ませても
  ノードは増えない。片方だけ読ませても、その場所の分だけ見える。
- **地図は「その版の関数の呼ぶフロー」で、版ごとに 1 枚。** 案に写した地図は
  取り込み時に `.v<N>.wf` の中にそのまま残る (消さない)。リポジトリの
  `gui/vibe.node` と `src/integration/plan/vibe.node` は**最新の 1 枚**。
  古い版の呼ぶフローは、古い版のファイルを見る。
- **辺の種類**: `calls` 渡す / `reads` 読むだけ / `writes` 書く (--out のみ) /
  `never` 渡してはいけない。
- `writes` が [2]→[6] にしか出ていないので、ワークフローが状態を書かないことが
  グラフだけで分かる。

```
$ ./bin/neodax-ui tpl-cpp --dir gui/vibe.node      # nodes=8  edges=7
$ ./bin/neodax-ui tpl-cpp --dir src/integration/plan/vibe.node   # nodes=12 edges=10
$ ./bin/neodax-ui tpl-cpp --dir <2 つを置いた場所>  # nodes=13 edges=17 (寄る)
```

## 1.7 個別削ぎ落とし継承 (汎用 = 具体が使わない残り)

汎用 (generic) の実装を 0 から書かない。**具体 (concrete) が使っている実装を
削って、残ったものを汎用とみなす。** これを個別削ぎ落とし継承と呼ぶ。

```
# == 個別削ぎ落とし継承 ==
# 直すのは shaved / scope の 2 つ。shaved は 1 行 3 語 (link と同じ)。
# 走る実装は base が決める。uses という別の欄は無い (base に統合)。
# pool は neodax が持つので、案では直さない (食い違えば判定が止める):
#   nx_vibe_code       in  src/integration/plan/nx_tplcpp.cpp
#   nx_vibe_code_the2  in  src/integration/plan/nx_tplcpp.cpp
#   nx_vibe_code_idea  in  src/integration/plan/nx_vibe_wf.cpp
#
# scope: nx_vibe_code
# scope: nx_vibe_code_idea
# shaved: nx_vibe_code_the2 in src/integration/plan/nx_tplcpp.cpp
```

`shaved` の `in <ファイル>` が「どのクラスから削ったか」の履歴。

判定 (`--judge`) が見るもの。**1 つでも食い違えば FINDING を出して取り込まない。**

| 見るもの | 合わないときの言葉 |
|---|---|
| `# base:` と名前が同じか | base が名前と違う |
| `shaved` が 3 語で、実装が pool にあり、`in` の先が本当の出どころか | shaved の書き方が違う / 出どころが違う |
| `scope` が pool の中か | 残りに無い実装 |
| pool に抜けが無いか | どちらにも無い |
| 走る実装 (base の実装) が `scope` に入っているか | 走る実装が残りに無い |
| `# uses:` が残っていないか | uses は廃止 (base に統合した) |

`shaved` と `scope` の両方に書いたものは **共通**。具体と共通の実装は、
削らずにそのまま汎用へ継承してよい。`shared=` として出すだけで FINDING にしない。

履歴が残るのは、削った先 (`in ファイル`) を案に書き、統合した版の索引にも
`impl=` を残すため。**前の版は消さない。**

## 1.8 案がエージェントに読めない点 (厳しく見た結果)

直したもの:

- `shaved` を `<-` から `in` にした。`<-` は link の 3 語 (a kind b) と形が違い、
  「辺の一種」と読まれる。3 語に揃えた。
- `pool` を案の宣言から外した。案に書かせると「pool を直せば通る」と誤解される。
  pool は neodax の定数 (`kImpl`) で、案は `shaved` / `scope` だけを持つ。
- 出どころ (`in ファイル`) を照合するようにした。嘘の出どころが履歴として残らない。
- `# base:` と名前の不一致を止めるようにした。同じ案が別の手法で走るのを防ぐ。
- 案に `# version:` の数値を書かせない。版は取り込み時に決まるので、
  案に数値があると「その版になる」と読まれる (ならない)。数値があれば止める。
- `step fill_<key>` の同名重複を 1 つにした。
- **`uses` を廃止して `base` に統合した。** 走る実装は `base` が決める。
  欄を 2 つ持つと、片方だけ直されて食い違う。

`pool` は**既存の実装の一覧**。案に無い名前は宣言できないが、それは当たり前で、
欠陥ではない。削ぎ落とし継承は「既存の実装を取り込むかどうか」の整理であって、
新しい実装を作る話ではない。pool に無い実装を足す道は 2 つだけ:
**実装を書く**か、**neodax が pool に入れる**か。案の側からは増やせない。

**残っている (未決) もの:**

1. **`scope` に資料 (`nx_vibe_code_idea`) が混ざる。** 実装と資料の区別が
   名前だけなので、「資料も実装として選べる」と読める。
2. **`impl_of()` は the1 / the2 しか知らない。** base を増やしたら、ここも直す
   (表と二重に持っている)。

## 1.9 揃えるものと残すもの

判定を書く前に、2 つの系列を分ける。混ぜると「違うから取り込まない」になる。

- **揃える (同じものにする)**: 分析の結果 (FINDING) と段 (COVERAGE の made / want)。
  同じ入力なら同じ出力でなければならない。案を取り込むときに見るのはこちら。
- **残す (そのまま置く)**: 選んだ実装 (`uses`)。版ごとに違ってよい。
  「前の版と同じ結果か」で判定してはいけない。

いまの judge は「悪くならない」「届く範囲が広がる」で、揃える側だけを見ている。
`uses` が版ごとに違うことを咎める検査は入っていない (入れてはいけない)。

## 2. 段ごとの通信先

```
要件 (spec)
  |
  v  [vibe]   nx_vibe_wf_ent_t.analyze   ← 多態 (the1 / the2 / 資料の版)
  |
  +-> [node] nx_tpl_graph_t                ← 既存の型 (読むだけ)
  |     +-> [hex]  nx_spec_read_int()      ← 既存
  |     +-> [cpp]  nx_tplcpp_emit_cpp()    ← 既存
  |     +-> [svg]  nx_tplcpp_svg()         ← 既存
  |
  +-> [書き込み] nx_ui_node_new/set/link/rm ← 既存。ワークフローからは呼ばない
```

| 段 | 関数 | 渡すもの | 受け取るもの |
|---|---|---|---|
| node | `nx_tplcpp_open(src,&g,&kind)` | 記述 | `nx_tpl_graph_t` |
| hex  | `nx_spec_read_int(data,size,f)` | バイト列 + `nx_field_t` | `uint64_t` |
| cpp  | `nx_tplcpp_emit_cpp(&g,ns,out)` | graph | C++ |
| svg  | `nx_tplcpp_svg(&g,path,out)` | graph | SVG |
| 書き込み | `nx_ui_node_new/set/link/rm` | 名前と値 | rc |
| 解放 | `nx_tplcpp_free(&g)` | graph | — |

**ワークフロー (the1/the2) は書き込みをしない。**
書き込みは `nx_ui_node_*` を人が呼ぶ。ワークフローは「見て、組んで、出す」だけ。

## 3. コマンドファイル (while 文の代わり)

cpp のコマンドを**ノードとして受け取り、書き込む**構文があるとは限らない。
そこで、コマンドを 1 行ずつ並べたファイルを読む段を置く。

```
# cmd.node  — 上から順に 1 行ずつ実行する。状態は持ち越さない。
node-new  --dir . --app x --kind state --key closed --label closed
node-set  --dir . --app x --kind state --key closed --label true
vibe      --spec req.txt --workflow the2
```

規則:
- 1 行 = 1 コマンド。`#` で始まる行は無視。
- 実行は `nx_cli_dispatch` を**そのまま呼ぶ** (実装を増やさない)。
- 途中で `rc != 0` になったら**そこで止める** (黙って続けない)。
- 何行目で止まったかを出す。

## 4. 未決 (実装前に決める)

1. **`nx_check_*()` の値の出どころ。**
   the2 で状態を持たないなら `nx_node::run("tabs")` の出力をその場で読む。
   **誰が `g_state_*` を更新するかを決める必要がある。**
2. **hex 段の範囲。** 抽象ノードのフィールドから `nx_field_t` を作るのか、
   既存の `nx_spec_t` を node に持たせるのか。
3. **svg は何を描くか。** the1 は手順の並び。the2 の UX 観点も同じ node から出すなら、
   `Step.cost` / `Step.requires` を読んで「2 手以上かかる所」を図に印を付ける形になる。
   (操作の重さは `nx_plan.hpp` の `Step` が既に持っている。新しい型は要らない)

## 5. 切り替え

`vibe --workflow the1|the2 [--wf-version N]` (既定 the1)。
名前と版の判定は `nx_vibe_wf_find()` だけが持つ。
案を扱うのは `--draft` / `--judge` / `--adopt`、表を出すのは `--list`。
**取り込むかどうかは neodax の判定が決める** (人が --adopt を押しても、
判定が通らなければ書かない)。

## 6. まだ確かめていないこと

- 「生成物がコンパイルできない」ことは再現済み (`nx_check_*` 未宣言)。
- それが段の欠落に由来するかは、the2 の段を書いてから確かめる。
- `nx_same` の埋め込みは暫定で the1 に入れた。the2 の段ができたら移すか決める。
- **案の判定はまだビルド後の実機で確かめていない。** draft → judge → adopt の
  3 段が通るかは、ビルドしてから `--list` と `--judge` で見る。

## 7. UX の観点 (比例尺度)

1 手 = 1 操作。**意味の数**で測る。
クリックが「開く」「選ぶ」「決める」を同時に意味するときだけ 1 手。
開いてから選ぶドロップダウンは 2 手。ホバーで開くものも「選ぶ」が残るので 1 手。

| 操作列 | 手数 | 判定 |
|---|---|---|
| ホバー→dropdown→字幕→選択→クリック→入力→確定 | 6 | NG |
| Cmd+; でポップアップ→マウス位置に字幕 | 2 | OK |
| 最近使った種類を右に常置 (隠れて同居) | 0 | OK |
| 文字はキー入力、確定もキー | 操作の切替 1 回 | OK |
