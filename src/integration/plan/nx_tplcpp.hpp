#ifndef NX_TPLCPP_HPP
#define NX_TPLCPP_HPP

/*
 * nx_tplcpp — 「テンプレート = C++ ファイル」の登録と学習。
 *
 * なぜ C++ ファイルなのか:
 *   修復の 1 手は、結局どこかの C++ の関数を呼ぶ。設定ファイル (TSV/JSON) に
 *   手順だけを書くと、実装と手順が離れて「書いたのに動かない」が起きる。
 *   そこで 1 テンプレート = 1 .cpp とし、その中に
 *     - 構成 (どのノードが何に依存するか) をコメントのヘッダとして
 *     - 実際の処理を C++ の関数として
 *   同居させる。構成は「最後の段 → 最初の段」の逆順で書く (逆構成)。
 *
 * ヘッダ書式 (テンプレート .cpp の先頭付近):
 *
 *   // ===== NX TEMPLATE =====
 *   // id: workspace-tabs.clean
 *   // kind: state
 *   // target: deepai-code:workspace-tabs:v1
 *   // node: detect   owner の無い surface を数える        (run: clean --dry-run)
 *   // node: prune    孤児 surface を JSON から除く         (run: persist)
 *   // node: persist  seq+1 で永続層へ書き戻す             (run: persist)
 *   // node: live     稼働中 store を同じ値にする          (run: live)
 *   // link: live requires persist
 *   // link: persist requires prune
 *   // link: prune requires detect
 *   // learn: graph=clean-v1
 *   // ===== /NX TEMPLATE =====
 *
 *   (以下に C++ の実装。ノード名と同じ関数を置いてよい)
 *
 * なぜ「逆構成」か:
 *   実行順は detect → prune → persist → live。学習で枝刈りするときは
 *   「最後に何をしたいか」から逆に辿る方が、失敗した段の手前だけを
 *   差し替えられる。だからヘッダは reverse で書く。
 */

#include <cstdio>
#include "../../../the2/presenter.hpp"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char id[160];
    char kind[64];
    char target[240];
    char label[200];
    char run[200];       /* 実行に使う既存コマンド名 (空なら表示のみ) */
    char element[96];    /* 対応する UI 要素 (カンマ区切り) */
    char action[96];     /* その要素で起きること */
    char file[512];
    int  line;
} nx_tpl_node_t;

typedef struct {
    int  from;           /* node index */
    int  to;
    char kind[24];       /* requires / next */
    int  pruned;         /* 学習で枝刈り済み */
} nx_tpl_edge_t;

typedef struct {
    nx_tpl_node_t *nodes;  size_t n_nodes;
    nx_tpl_edge_t *edges;  size_t n_edges;
    int  *order;           /* 実行順 (node index) */
    size_t n_order;
    int  *ring;            /* 同じ ring は同じ annulus (段 = 深さ) */
    int   n_rings;         /* 環に属するノードの数 (自分に戻れるノード) */
    /* 端点が見つからず捨てた link。捨てたことを黙って隠さない。 */
    size_t n_dangling;
    char  dangling[8][96];
    /* 同名で寄せたノード (どちらを残したか)。 */
    size_t n_merged;
    char  merged[8][160];
    char  graph[128];
} nx_tpl_graph_t;

/* dir 配下の *.cpp を読んで構成を集める。0=成功。 */
int nx_tplcpp_scan(const char *dir, nx_tpl_graph_t *out);
void nx_tplcpp_free(nx_tpl_graph_t *g);

/* ---- 中核の入口: 種類を auto で受ける ----
 *
 * 呼び側が「これは cpp か svg か node か」を先に判定して、
 * それに合わせて関数を選ぶ必要をなくす。渡すだけで中で振り分ける。
 *
 *   src に渡せるもの:
 *     * ディレクトリ      → 中の資産を全部読む (部分資産も可)
 *     * .cpp ファイル     → その資産を読む
 *     * .svg ファイル     → 図からノードと矢印を拾って構成にする
 *     * .tsv / .txt       → 1 行 1 ノード/リンクとして読む
 *     * 上の文字列そのもの → 中身で判定して読む
 *
 * 戻り: 0=成功 / <0=読めない。kind に何として読んだかを返す。
 */
typedef enum {
    NX_TPL_SRC_DIR = 0,
    NX_TPL_SRC_CPP,
    NX_TPL_SRC_SVG,
    NX_TPL_SRC_NODE,
    NX_TPL_SRC_HEX,
    NX_TPL_SRC_NONE
} nx_tpl_src_kind_t;

int nx_tplcpp_open(const char *src, nx_tpl_graph_t *out, nx_tpl_src_kind_t *kind);

/* 渡されたものが何として読めるかだけを返す (読まない)。 */
nx_tpl_src_kind_t nx_tplcpp_probe(const char *src);

/* 種類の名前 (表示用)。 */
const char *nx_tplcpp_kind_name(nx_tpl_src_kind_t k);

/* 実行順・依存・学習状態を表示する。 */
int nx_tplcpp_dump(const nx_tpl_graph_t *g, FILE *out);

/* annulus (SCC リング) + ノード + エッジを SVG に書く。 */
int nx_tplcpp_svg(const nx_tpl_graph_t *g, const char *path, FILE *out);

/* 学習: グラフ単位で分岐の成否を記録する (nx_strategy の有界記憶を使う)。 */
int nx_tplcpp_record(const nx_tpl_graph_t *g, const char *branch, int ok, FILE *out);

/* ---- 2 層に分ける ----
 *
 *   第 1 層「何がしたいか」        intent ノード。目的だけを持ち、手順を持たない。
 *   第 2 層「どう操作するか」      plan ノード。手順。intent から導出する。
 *
 * 目的 (intent) と手順 (plan) を同じ種類のノードに混ぜると、
 * 目的を変えたときに手順が古いまま残る。辺の向きも変わる。
 *   intent --goal-->  ...   (何を達成するか。手順ではない)
 *   plan   --step-->  ...   (実際の操作の順)
 * ここでは intent を先に確定させ、そこから plan の順序を組む。
 */

typedef enum {
    NX_TPL_KIND_OTHER = 0,
    NX_TPL_KIND_INTENT,   /* 何がしたいか */
    NX_TPL_KIND_PLAN      /* どう操作するか */
} nx_tpl_layer_t;

/* ノード名 (id) から層を返す。intent / goal / 目的 なら第 1 層。 */
nx_tpl_layer_t nx_tplcpp_layer_of(const char *id);

/* グラフの 2 層のうち「何がしたいか」の並びを出す (第 1 層だけ)。
   order は intent ノードの添字。達成順 (goal 辺の向き) で並ぶ。
   plan があれば plan の添字も out_plan に返す (無ければ -1)。
   0=成功 / <0=読めない。 */
int nx_tplcpp_intent(const nx_tpl_graph_t *g, int *out_intent, size_t *n_intent,
                     int *out_plan, size_t *n_plan);

/* ---- 仮想変数 (var) ----
 *
 * 変数が要るかどうかは、最後まで決めない。
 * まず「この手順は入力 A を受けて出力 B を出す」という nodes を作り、
 * 変数は仮想 (名前だけ) で置いておく。最後に
 *   origin=existing  … 既にある変数を名指しで使う
 *   origin=new       … 新しい変数を作る
 *   origin=virtual   … まだ決めない (生成時に TODO コメントになる)
 * を付ける。最初から new と決めないので、既存で足りるものを作らない。
 *
 * ノード id が "var:" で始まるものを仮想変数として扱う。
 * label は "output from -> input to" の形 (矢印は -> か =>)。
 */
typedef enum {
    NX_TPL_VAR_VIRTUAL = 0,
    NX_TPL_VAR_NEW,
    NX_TPL_VAR_EXISTING
} nx_tpl_var_origin_t;

typedef struct {
    char name[96];
    char origin[16];     /* virtual / new / existing */
    char existing[96];   /* origin=existing のときの実名 */
    char from[96];       /* 供給元 (空なら入力) */
    char to[96];         /* 需要先 (空なら出力) */
} nx_tpl_var_t;

/* グラフから仮想変数を取り出す。out は呼び側が用意した配列。 */
int nx_tplcpp_vars(const nx_tpl_graph_t *g, nx_tpl_var_t *out, size_t *n);

/* 仮想変数の決着を 1 行で表示する (virtual/new/existing の件数付き)。 */
int nx_tplcpp_vars_dump(const nx_tpl_graph_t *g, FILE *out);

/* ---- 検証 (模範例の適合) ----
 *
 * 作った手順が「模範例」に当てはまるかを、ループ (1 周ずつ状態を移す) と
 * 網羅 (一括で全状態を計算する) の両方で確かめる。片方だけだと、
 * ループがたまたま通るだけの手順を「正しい」と誤認する。
 *
 * 模範例は "start -> a -> b -> c" の形の 1 行 (または nodes の列)。
 * 0=適合 / 1=不適合 / <0=読めない。
 */
int nx_tplcpp_verify(const nx_tpl_graph_t *g, const char *example, FILE *out);

/* 模範例に合わないとき、足りない辺を繋いで直す。
   「見つからない」を人に返すのではなく、辺を 1 本足して再検証まで済ませる。
   戻り値: 0=直った / 1=直せない / <0=読めない。
   out_node には、次にエラーが出ている場所 (id) を入れる。 */
int nx_tplcpp_fix(nx_tpl_graph_t *g, const char *example, FILE *out);

/* ---- クロスプレイの土台 ----
 *
 * アプリをまたぐ作業 (楽譜 + 音 + ブラウザ) を 1 つの部品にしない。
 * 状態 ("何を開いているか") をグラフにし、操作はコマンドとして並べる。
 * ここで作るのは骨組みだけ。中身 (再生・解析・取り込み) は後で埋める。
 *
 * open で扱える種類を広げる:
 *   .html / .htm   … 見出し・リンク・本文行を拾う (取り込みの入口)
 *   .pdf           … ページ数とテキスト行を拾う (PDFKit は GUI 側)
 *   .mp3 / .wav / .m4a … 再生対象として 1 ノードだけ置く
 *   .mscz / .mscx  … MuseScore のファイル (zip か XML) を中身で判定
 */
typedef enum {
    NX_TPL_SRC_HTML = 0,
    NX_TPL_SRC_PDF,
    NX_TPL_SRC_AUDIO,
    NX_TPL_SRC_SCORE,
    NX_TPL_SRC_COUNT
} nx_tpl_extra_kind_t;

/* 1 ファイルを「別アプリの代わり」に読む。アプリは起動しない。
   html  → 見出し / リンク / 本文行
   pdf   → %PDF のページ数と /Title (PDFKit 無しで読める範囲)
   score → mscx/musicxml の XML、mscz は zip の目次
   audio → ヘッダから推定した情報
   0=読めた / 1=知らない種類 / <0=読めない */
int nx_desk_open(const char *path, FILE *out);

/* ---- ブラウザのチート (作業用フォルダに置く) ----
 *
 * チートはコードではなく「行の列」で持つ。1 行 = 1 操作。
 *   click <selector>        … 要素を押す
 *   fill  <selector> <text> … 入力する
 *   key   <key>             … キーを送る
 *   wait  <ms>              … 待つ
 *   extract <selector>      … 取り込む
 *   goto  <url>             … 移動する
 * 置き場は <作業用フォルダ>/browser/ の 1 ファイル 1 チート。
 * アプリを起動しない。実行結果は "やったつもり" の列として返す。
 *
 * cheat_save : 名前と行から 1 ファイル作る (既存は上書き)
 * cheat_list : 置き場にあるチートの一覧
 * cheat_run  : 1 つを走らせて、状態の列を返す
 */
int nx_desk_cheat_save(const char *work, const char *name, const char *const *lines,
                       size_t n, FILE *out);
int nx_desk_cheat_list(const char *work, FILE *out);
int nx_desk_cheat_run(const char *work, const char *name, const char *html, FILE *out);

/* ---- バイブコーディング (状態は型を持たず、チェック関数を都度呼ぶ) ----
 *
 * 状態を変数として持たない。struct State も作らない。
 * 要るときにチェック関数を呼んで、その場で確かめる。
 *   ok_score()   … いま楽譜が開いているか
 *   ok_audio()   … いま音が出ているか
 * 条件は引数で渡す (guard 式は書かない)。
 *
 * 手順が見つからないときは、警告を出して終わりにしない。
 * 並びを変え、まとめ方を変えて、通るまで実際に試す (エミュレート)。
 * オーバーヘッドがある並びは「アルゴリズムが間違っている」として捨てる。
 *
 *   state  <名前> <値>              … いまの状態 (引数)
 *   goal   <名前> k=v, k=v          … 可能な目的
 *   step   <名前> k=v, k=v          … その手順が成立させる条件
 *   file   <名前> <パス>
 *   opt    allow-auto
 */
typedef struct nx_vibe {
    const char *spec;        /* state / goal / step / file / opt の行 */
    const char *ns;
    const char *out;
    int allow_auto;

    /* 状態の変化を引数で渡す: "名前=値" の組 (state 行より優先) */
    const char *const *state_pairs;
    size_t n_state_pairs;

    /* 変更してよいファイルの範囲: "名前 パス" の組。ここだけ書ける。
       範囲外に書こうとする手順は、候補から外す。 */
    const char *const *writable;
    size_t n_writable;

    /* フローの順番を引数で渡す: "a b c" のような並び。
       渡されたら、その順番を固定して分析する (並べ替えない)。 */
    const char *flow;

    /* どのワークフローで組むか (nx_vibe_wf.h)。
       名前の判定は nx_vibe_wf_find() だけが持つ。ここには
       「選ばれた結果」だけを置く。 */
    int workflow;

    /* 選ばれた版と、資料 (アイデア) の在り処。
       資料のときは analyze が nx_vibe_code_idea になり、
       この 2 つを読んで、base の手法に要件と案を合わせて渡す。 */
    int wf_version;
    const char *wf_path;
} nx_vibe_t;

/* いまのワークフロー (the1)。既存の資産をそのまま使う。
   選ばれた版が資料 (受け取った案) でも、実際に組むのはこの関数。 */
int nx_vibe_code(const nx_vibe_t *v, FILE *out);
/* 既存の the1 実装から Screen を返す追加入口。 */
int nx_vibe_code_present(const nx_vibe_t *v, FILE *out,
                         the2_presenter::Screen *screen);

/* 次のワークフロー (the2) の入口。依存の順に並べ、観測の事実で判定する。
   ここも状態は書かない (書くのは node-* と fix/apply)。
   the1 を書き換えずに、入口だけを分けて足した。 */
int nx_vibe_code_the2(const nx_vibe_t *v, FILE *out);
/* 既存の the2 実装を動かし、意味 Model から作った Screen を返す表示用入口。 */
int nx_vibe_code_the2_present(const nx_vibe_t *v, FILE *out,
                              the2_presenter::Screen *screen);

/* ワークフロー (circuit) の入口。step を gate とみなし、依存で段 (level) を
   求める。同じ段は並列 (std::async)、段と段は直列でつなぐ。C++ は最後に出す。
   日本語の説明のまま gate の本体に残す (曖昧さは原文で)。 */
int nx_vibe_code_circuit(const nx_vibe_t *v, FILE *out);
/* circuit の既存分析結果を Presenter の Screen としても返す。 */
int nx_vibe_code_circuit_present(const nx_vibe_t *v, FILE *out,
                                 the2_presenter::Screen *screen);

/* ワークフロー (amb) の入口。曖昧さの回路: 1 つの変数に引数の型 (次元) を
   複数設定し、話題ごとに未確定/肯定/否定へ逐次更新する。
   先頭語の行が変数 (行の残りが第 1 の次元)、| で始まる行がその次の次元。
   1 行 = 1 次元。C++ は --out のときだけ出す。 */
int nx_vibe_code_amb(const nx_vibe_t *v, FILE *out);
/* amb の既存出力を保ったまま、同じ結果から Screen を返す追加入口。 */
int nx_vibe_code_amb_present(const nx_vibe_t *v, FILE *out,
                             the2_presenter::Screen *screen);

/* 状態を 1 行ずつ並べた「机」を作る。引数はいま開いているもの。 */
int nx_tplcpp_desk(const char *const *open, size_t n_open, const char *ns, FILE *out);

/* グラフを 1 つの .cpp にする。書き手はここ 1 つだけにする。
 *
 * なぜ要るか:
 *   書き手が機能ごとに分かれると、同じテンプレートでも出てくる C++ が
 *   違って食い違う。読み手 (nx_tplcpp_open) が受け取れる形式
 *   (TPL ヘッダ + C++ 本体) を、ここでだけ書く。
 *
 * src には open と同じもの (dir / .cpp / .svg / .tsv / hex / 文字列) を渡せる。
 * ns が空なら graph id から作る。path が空なら標準出力へ出す。
 * 0=成功 / <0=読めない。
 */
int nx_tplcpp_export(const char *src, const char *ns, const char *path, FILE *out);

/* 読み取ったグラフを、ノードの並び (実行順) の表として C++ に書く。
   nx_tplcpp_export の中核。単体でも呼べる。 */
int nx_tplcpp_emit_cpp(const nx_tpl_graph_t *g, const char *ns, FILE *out);

/* 既定のテンプレート置き場 (~/.neodax/templates)。 */
const char *nx_tplcpp_default_dir(void);

#ifdef __cplusplus
}
#endif

#endif /* NX_TPLCPP_HPP */
