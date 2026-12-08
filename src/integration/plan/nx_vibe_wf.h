#ifndef NX_VIBE_WF_H
#define NX_VIBE_WF_H

/*
 * nx_vibe_wf — ワークフロー (分析手法) の名前・版・差し替え。
 *
 * なぜ要るか:
 *   分析アルゴリズムは 1 本しかないのではなく、条件によって選ぶ。
 *   どれを使うかは、要件 (spec) ではなく 1 か所で決める。
 *   呼ぶ側は「名前と版」を渡すだけにし、if 連鎖を書かない。
 *
 * 二種類を同じ表に載せる:
 *   実装 (コード) … 組み込み。nx_vibe_code / nx_vibe_code_the2。
 *   資料 (アイデア) … ビルドと無関係なテキスト。neodax が作り、人が直す。
 *                     取り込むかどうかは判定 (judge) が決める。
 *
 * 使わないコードがあってもよい。どれを使うかは、ここで決める。
 *
 * 2 つの系列を混ぜない:
 *   揃える (同じものにする) … 分析の結果と段。同じ入力なら同じ出力。
 *                             案を取り込むとき、これが変わっていないかを見る。
 *   残す (そのまま置く) …     選んだ実装 (uses)。版ごとに違い、揃えない。
 *                             「前の版と同じ結果か」で判定してはいけない。
 */

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 中身は nx_tplcpp.hpp。ここでは名前だけ分かればよい。 */
struct nx_vibe;

/* 分析手法。状態は書かない (書くのは node-* と fix/apply)。 */
typedef int (*nx_vibe_analyze_fn)(const struct nx_vibe *v, FILE *out);

/* 1 つの手法。名前が同じでも版が違えば別物として扱う。 */
typedef struct {
    const char *name;               /* "the1" / "the2" */
    int         version;            /* 手法の版 */
    nx_vibe_analyze_fn analyze;     /* 実装。資料でもこれが入口になる */
    const char *path;               /* 資料の在り処 (NULL なら実装そのもの) */
    const char *note;               /* 何が違うか (表示用) */
} nx_vibe_wf_ent_t;

/* 名前 + 版 → 手法。版 0 はその名前の最新。無ければ NULL。
   取り込んだ資料 (アイデア) も含めて探す。 */
const nx_vibe_wf_ent_t *nx_vibe_wf_find(const char *name, int version);

/* 名前 → 最新の版。無ければ NULL。 */
const nx_vibe_wf_ent_t *nx_vibe_wf_latest(const char *name);

/* 新ワークフローの案 (アイデア) を作る。
   ビルドとは無関係な資料で、実装ではない。要件から組む。
   name は統合先の名前。path が空なら標準出力へ。 */
int nx_vibe_wf_draft(const struct nx_vibe *v, const char *name,
                     const char *path, FILE *out);

/* 案を既存のワークフローに統合してよいか判定する。
   戻り値: 0=よい / 1=やめる / <0=読めない */
int nx_vibe_wf_judge(const struct nx_vibe *v, const char *name,
                     const char *path, FILE *out);

/* 判定を通った案を、既存のワークフローの次の版として統合する。
   戻り値: 0=統合した / 1=判定で止めた / <0=読めない */
int nx_vibe_wf_adopt(const struct nx_vibe *v, const char *name,
                     const char *path, FILE *out);

/* 表を出す (名前・版・実装か資料か・何が違うか)。 */
int nx_vibe_wf_list(FILE *out);

/* 資料から読む手法の入口。表の analyze に載る。
   ファイルの "# base:" の手法に、要件と案を合わせて渡す。 */
int nx_vibe_code_idea(const struct nx_vibe *v, FILE *out);

/* 互換: 番号 ↔ 名前。番号は表の並び (0=the1, 1=the2)。 */
const char *nx_vibe_wf_name(int wf);
int nx_vibe_wf_parse(const char *name);

typedef enum {
    NX_VIBE_WF_THE1 = 0,
    NX_VIBE_WF_THE2 = 1,
    NX_VIBE_WF_COUNT
} nx_vibe_wf_t;

#ifdef __cplusplus
}
#endif

#endif /* NX_VIBE_WF_H */
