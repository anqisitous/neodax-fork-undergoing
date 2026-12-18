#ifndef NX_AMB_HPP
#define NX_AMB_HPP

/*
 * nx_amb — 曖昧さの回路 (tools/amb) の実行部。
 *
 * why:
 *   tools/amb は生成 (ambgen → amb.cpp → clang++) を毎回挟んでいた。
 *   特定の関数を呼ぶたびに検証の往復をしないで、直接実行できるようにする。
 *   このヘッダが実行部の本体。生成器 (ambgen) も同じ dims.tsv / skip.tsv を
 *   読むので、直接実行と生成の結果が食い違わない。
 *
 * 形:
 *   Amb        : 1 つの変数。slots (次元ごとの状態) と args (引数の型の設定)
 *   apply      : 1 次元を更新 (通常) または スキップ (引数の写しを結果に)
 *   run        : topic と答え (dim_N=0/1/2) を受けて dims.tsv の並びで逐次適用
 */

#include <map>
#include <string>
#include <vector>

namespace nxamb {

enum class Unc { Unknown = 0, Yes = 1, No = 2 };

struct Amb {
    std::map<std::string, Unc> slots;                 /* 次元ごとの状態 */
    std::map<std::string, std::string> args;          /* 引数の型の設定 */
};

struct Dim {
    std::string id;        /* dim_<番号> */
    std::string name;      /* dims.tsv の名前 */
    std::string question;  /* その次元の問い */
    bool skip = false;     /* skip.tsv にあるか */
};

/* dims.tsv / skip.tsv を読む。skip は 2 引数目 (省略可)。 */
std::vector<Dim> load_dims(const char *dims_path, const char *skip_path);

/* 1 次元を適用。skip ならスロットは変えず、今の状態を args に写す。 */
void apply(Amb &a, const Dim &d, Unc v);

/* topic ごとの逐次適用。answers は dim_N=0/1/2。出力は run の形式。 */
void run(const std::string &topic, const std::vector<Dim> &dims,
         const std::map<std::string, Unc> &answers, FILE *out);

const char *unc_name(Unc u);

} // namespace nxamb

#endif
