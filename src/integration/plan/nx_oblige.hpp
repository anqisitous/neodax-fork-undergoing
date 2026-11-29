#ifndef NX_OBLIGE_HPP
#define NX_OBLIGE_HPP

/*
 * nx_oblige — 手順を評価関数で選ばない。目的 (intent) を受け取り、
 *             必要な手順 (plan) と、その根拠 (search) を出す。
 *
 * なぜ評価関数をやめるか:
 *   これまでは board に score を付け、値の大きい board を「良い」と
 *   していた (nx_arena / nx_bestfix / nx_strategy)。点数は誰かが決めた
 *   重み (stale*10 + refs*5 …) で、目的が変われば点数も変えねばならない。
 *   点数が無いと「なぜその手順か」を言えないし、
 *   「点数は高いが UX では悪い」手順を弾けない。
 *
 *   ここでは点数に代えて義務 (obligation) を書く。
 *   目的の違反はすべて「観測の形」で言い切れる。
 *   手順は、目的を達成する (achieve) か、理由を付けて退ける (waive)。
 *   選ぶ比較は使わない: 手順は前から試し、最初に全部の義務を満たしたものを採る。
 *
 * 目的 (intent) — 状態 JSON だけを見て判定できるもの:
 *   alive    scope を指定しなければ「生きている実体」= owner を持つ実体。
 *            scope を指定すれば「この scope の実体」だけを見る。
 *   no-dangling  scope 内の参照はすべて解決すること (双方がわかる形で)。
 *   unique   scope 内に同じ正準 (id) の実体が 1 つだけ。
 *   preserved id で指した実体はそのまま残ること (手順の副作用の検査)。
 *   live     scope 内の実体が、稼働中ストアでも同じであること。
 *            永続層だけ直すと次の persist で戻るので、live を目的に入れた
 *            手順は、稼働中ストアまで届いたことを観測で示さなければ成就しない。
 *
 * UX:
 *   手順も「観測の形の義務」で縛る。数字で早さを比べない。
 *   ux.user-only  : 代行操作 (agent が押す) を使わない。CLI では常に成立。
 *   ux.one-pass   : 書き込みは 1 回。続けて書く段は 1 段にまとめる。
 *   ux.no-reload  : 手順に reload / 再起動 / kill が無い。
 *   成就しなかった義務は SEARCH 行に理由 (unreachable / needs-user) 付きで出る。
 *
 * 観測 (fact) には credit が付く。Cheat を許さないため:
 *   user   : ユーザーの操作 (状態ファイル / 稼働中ストアの観測)。
 *   probe  : neodax 自身の観測 (レベルが同じなので不可)。
 *   agent  : agent の操作。UX を判定するには使えるが、状態の事実には足りない。
 */

#include <cstdio>
#include <string>
#include <vector>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    NX_CRED_USER = 0,   /* ユーザーの操作・ファイル              */
    NX_CRED_PROBE,      /* ユーザーと同じ観測 (neodax の読取)     */
    NX_CRED_AGENT       /* agent の操作 (UX の判定にだけ使える)   */
} nx_credit_t;

typedef struct {
    const char *name;
    nx_credit_t credit;
} nx_intent_t;

typedef struct {
    const char *name;
    const char *why_ok;      /* 成就した理由 (観測の種類)            */
    int         waived;      /* 0=成就 1=理由付きで退けた            */
    char        reason[200]; /* waived のときの理由                  */
} nx_obligation_t;

/* 手順 (plan の候補)。名前は nx_pipeline.h の nx_strategy_t と衝突しない。 */
typedef struct nx_move_t {
    const char *id;
    const char *title;       /* UX に出す 1 行                      */
    int         steps;       /* この手順が持つ状態遷移の数           */
    int         writes;      /* 永続層への書き込み回数               */
    int         needs_live;  /* 稼働中ストアまで届ける必要があるか   */
    int         preserved;   /* 残す実体 (消さない) の数             */
    int         drops;       /* 消す実体の数                         */
    int         renames;     /* id を書き換える実体の数              */
} nx_move_t;

typedef struct {
    const char *intent;
    const char *id;          /* 採った手順 (無ければ NULL)           */
    int         ok;          /* すべての義務を満たしたか              */
    int         steps;
    int         writes;
    nx_obligation_t *obl;    /* 義務ごとの結果                       */
    int         n_obl;
} nx_plan_t;

typedef struct {
    const char *id;
    int         tried;
    int         ok;
    char        why[240];    /* 採らなかった理由                     */
} nx_candidate_t;

/* 目的を名前から得る。NULL はオプションの意味を変えない (既定へ)。
     "live"  …  既定の目的に live を加える (手順が稼働中ストアまで届く)
     それ以外の名前は目的の集合として読む。 */
int nx_oblige_resolve(const char *given, const nx_intent_t **out, int *n);

/* 手順の候補 (導出順。比較はしない)。 */
int nx_oblige_moves(const char *state_json, nx_move_t *out, int cap);

/* 1 つの手順を、目的のすべての義務で検証する。状態には書かない。
   live_reached: 稼働中ストアの観測結果 (-1 未観測 0 届いていない 1 届いた)
   user_only  : 1 なら agent の代行操作を禁止 (CLI は常に 1)。
   戻り値 0=すべて満たした 1=満たさない <0=読めない。 */
int nx_oblige_check(const char *state_json, const nx_intent_t *intents, int n_intent,
                    const nx_move_t *st, int live_reached, int user_only,
                    nx_plan_t *out);

void nx_oblige_free(nx_plan_t *p);

/* 候補を前から試し、最初に全部を満たしたものを採る (点数で並べない)。
   何も満たさなければ ok=0 で最も多くの義務を満たした手順を返し、
   満たせなかった義務を reason 付きで残す (黙って選ばない)。 */
int nx_oblige_search(const char *state_json, const nx_intent_t *intents, int n_intent,
                     int live_reached, int user_only, nx_plan_t *out,
                     nx_candidate_t *trace, int *n_trace, int cap);

/* 表示 (1 行 1 義務。intent / strategy / obligation / search の形)。 */
int nx_oblige_dump(const nx_plan_t *p, const nx_candidate_t *trace, int n_trace,
                   FILE *out);

#ifdef __cplusplus
}
#endif

#endif /* NX_OBLIGE_HPP */
