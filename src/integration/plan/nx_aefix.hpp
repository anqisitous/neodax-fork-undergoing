#ifndef NX_AEFIX_HPP
#define NX_AEFIX_HPP

/*
 * nx_aefix — ae 問題 fix の「浅く並列な 1 往復分析」の骨格。
 *
 * 要件: notes/aefix_plan.md。ここで決めるのはラウンドの順序だけ。
 *
 *   observe → sweep (浅く並列) → pile に積む → derive → 探索範囲を絞る → 次のラウンド
 *
 * なぜ状態の型を持たないか:
 *   チェックは「事実を受け、その場で確かめる関数」。struct State や段階の
 *   列挙を作ると、状態の変化を型が覚えてしまい、チェックを都度呼ぶ形
 *   (この設計の芯) が消える。
 *
 * なぜ関係を表で持つか:
 *   a と b がオーバーヘッド、b と c が並列のとき、a と c の関係をまた
 *   1 から分析し直すのは 2 度目でまだ無駄。関係は材料のペアに対して
 *   1 回だけ判定し、表に載せる。分岐の計算量は変わらず、処理は
 *   この 1 つのクラス (この 1 つのファイル) の中で完結する。
 *
 * チェックは副作用的にしない:
 *   sweep の途中で状態を書くと、並列に回したほかのチェックの前提が崩れ、
 *   pile の行の根拠が消える。状態の導出は derive 行で要請し、quit も
 *   その場で起こさない。実行はラウンドの境界 (全スレッドの合流後) だけ。
 */

#include <cstdio>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 事実 (材料の 1 行)。splice の TSV と同じ 1 行 3 列。
   文字列は run の間だけ有効 (呼び側が持つ)。 */
typedef struct {
    const char *kind;
    const char *key;
    const char *value;
} nx_aefix_fact_t;

/* チェック。状態の型は持たない。材料の番号と関数だけ。
   fn は観測だけを行い、書き換えない。
   material が同じチェックはオーバーヘッド (順に置く)。違えば並列。 */
typedef struct {
    int material;
    void (*fn)(const nx_aefix_fact_t *facts, size_t n_facts,
               struct nx_aefix_sink *sink, int check_pos);
} nx_aefix_check_t;

/* Sink。pile への追加はこの 1 箇所だけ。行の形は <check>\t<kind>\t<key>\t<value>。
   kind:
     finding … 問題。key/value は根拠。
     derive  … 状態の導出。導出された事実は kind="derive"、key/value は
               書いた通り。導出したチェックの材料に入り、次のラウンドの
               探索範囲を「その先」に変える。
     quit    … ae を落とす要請。key は pid、value は pending。境界で
               nx_aefix_quit_now が受け持ち、結果 (sent / failed) を同じ行に
               書き戻す。1 つの出来事が 2 行にならない (事実と結果を混ぜない)。
     merged  … 冗長なチェックを 1 つに寄せた記録。黙って消さない。 */
typedef struct nx_aefix_sink nx_aefix_sink_t;
void nx_aefix_sink_add(nx_aefix_sink_t *s, int check,
                       const char *kind, const char *key, const char *value);

/* ラウンドを回す。順序を知るのはここだけ。
   checks : リストの位置が id (名前は持たない)。
   guide  : チェック位置ごとの指針 1 行 (無ければ NULL / 短い配列でもよい)。
   facts  : observe が集めた事実。
   出力: ROUND 行 (ラウンドの境界 1 行だけ。逐一の分析ログは出さない)、
         pile の全行、GUIDE 行、最後に VERDICT 行。
   戻り: 0=成功 / <0=失敗。 */
int nx_aefix_run(const nx_aefix_check_t *checks, size_t n_checks,
                 const char *const *guide, size_t n_guide,
                 const nx_aefix_fact_t *facts, size_t n_facts,
                 int max_rounds, FILE *out);

/* ae の案件リスト (nx_case_ae.cpp の 1 ファイル)。位置が id。
   戻り値の配列と guide は静的に生きる。 */
size_t nx_case_ae_list(const nx_aefix_check_t **out_checks,
                       const char *const **out_guide);

/* 低レベルに雑に落とす。待ち時間が特定できないときに使う。
   待ち時間を測るコードは書かない (測れないものは待たない)。
   app 自体に quit コマンドが無い前提。pile には何も足さない (呼び側が
   要請の行に結果を書き戻す)。sink / check_pos は互換のために受け取るだけ。 */
int nx_aefix_quit_now(int pid, nx_aefix_sink_t *sink, int check_pos);

#ifdef __cplusplus
}
#endif

#endif /* NX_AEFIX_HPP */
