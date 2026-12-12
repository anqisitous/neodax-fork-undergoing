// nx_aefix.cpp — ラウンドの順序を知る唯一の場所。
//
// sweep の並べ方:
//   探索範囲 (チェック位置の列) を材料ごとに 1 組へ寄せる。
//   組の中はリストの順のまま逐次 (材料が同じ = オーバーヘッド = 順に置く)。
//   組と組はスレッドで同時に回す (材料が違う = 並列)。
//   1 組 1 スレッド 1 つの box で受け、合流後に splice する
//   (notes/validate_ranges_range.hpp の stage / box / splice と同じ形)。
//
// 関係の表 (Relation):
//   材料 a,b の関係は 1 回だけ判定して表に載せる。以後は表引き。
//   a と b が重なり、b と c が重なる場合も、a と c の関係をまた
//   1 から分析し直さない。表は材料の番号で引く (名前では引かない)。
//
// 出力は pile とラウンドの境界 1 行だけ。逐一の分析ログは出さない。

#include "nx_aefix.hpp"

#include <signal.h>
#include <sys/types.h>

#include <algorithm>
#include <cstdlib>
#include <deque>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

/* pile の 1 行。 */
struct Row {
    int check;
    std::string kind, key, value;
};

/* ヘッダが宣言した struct nx_aefix_sink をここで完成させる。
   名前空間に入れない: ヘッダの typedef が指すのは大域の同名 struct で、
   無名名前空間の中で定義すると別の型になってしまう。 */
struct nx_aefix_sink {
    std::vector<Row> *box;
};

namespace {

/* 関係の判定はここ 1 か所。材料が同じものは同じ組に入る (= 順に置く)。
   以前は材料のペアを std::map に覚える表を持っていたが、表引きの結果は
   「材料が同じか」だけで、組分けが既に同じことを決めていた。判定を 2 つ
   持たない。 */
inline bool overhead(int a, int b) { return a == b; }

} // namespace

void nx_aefix_sink_add(nx_aefix_sink_t *s, int check,
                       const char *kind, const char *key, const char *value) {
    if (!s || !s->box || !kind) return;
    Row r;
    r.check = check;
    r.kind = kind;
    r.key = key ? key : "";
    r.value = value ? value : "";
    s->box->push_back(r);   /* 追加箇所はここだけ。 */
}

int nx_aefix_quit_now(int pid, nx_aefix_sink_t *sink, int check_pos) {
    if (pid <= 0) return -1;
    /* 低レベルに雑に。app 側の quit コマンドの有無を確かめない
       (確かめる待ちのほうが高い)。
       結果を pile に足さない: 足すと 1 つの出来事が 2 行になり、事実と
       操作の結果が混ざる。結果は呼び側が「要請の行」に書き戻す。 */
    const int rc = kill((pid_t)pid, SIGTERM);
    (void)sink;
    (void)check_pos;
    return rc;
}

extern "C" int nx_aefix_run(const nx_aefix_check_t *checks, size_t n_checks,
                            const char *const *guide, size_t n_guide,
                            const nx_aefix_fact_t *facts, size_t n_facts,
                            int max_rounds, FILE *out) {
    if (!out) out = stdout;
    if (!checks || n_checks == 0) {
        std::fprintf(out, "aefix: チェックのリストが空\n");
        return -1;
    }
    if (max_rounds <= 0) max_rounds = 8;   /* 無限に回さない。範囲が先に尽きる。 */

    std::vector<Row> pile;        /* 積み上げ。消さない。 */
    nx_aefix_sink_t root = { &pile };
    nx_aefix_sink_t *const root_sink = &root;

    /* 冗長は登録の 1 箇所で 1 つに寄せる。条件で「どちらを回すか」を選ばない。
       寄せたことは pile に 1 行出す (黙って消さない)。 */
    std::vector<int> list;        /* 使うチェックの位置 (元の位置のまま)。 */
    for (size_t i = 0; i < n_checks; i++) {
        bool dup = false;
        for (size_t j = 0; j < list.size() && !dup; j++)
            if (checks[list[j]].material == checks[i].material &&
                checks[list[j]].fn == checks[i].fn)
                dup = true;
        if (dup) {
            nx_aefix_sink_add(root_sink, (int)i, "merged", "position",
                              "同じ材料+同じ関数。1 つに寄せた");
            continue;
        }
        list.push_back((int)i);
    }

    /* 探索範囲。最初は全チェック。 */
    std::vector<int> range = list;
    std::vector<nx_aefix_fact_t> round_facts(facts, facts + n_facts);
    /* derive が作る事実の実体。deque にする: 追加が既存の要素の
       アドレスを動かさない (fact はそのアドレスを借りる)。 */
    std::deque<std::string> owned;

    for (int round = 1; round <= max_rounds && !range.empty(); round++) {
        /* --- sweep: 材料ごとに 1 組。組の中はリスト順の逐次。 --- */
        std::vector<std::vector<int> > groups;   /* 組 = 同じ材料 (リスト順) */
        std::vector<int> gmat;                   /* 組の材料 (出てきた順) */
        for (size_t i = 0; i < range.size(); i++) {
            const int m = checks[range[i]].material;
            size_t g = 0;
            while (g < gmat.size() && gmat[g] != m) g++;
            if (g == gmat.size()) {
                groups.push_back(std::vector<int>());
                gmat.push_back(m);
            }
            groups[g].push_back(range[i]);
        }

        std::vector<std::vector<Row> > boxes(groups.size());
        std::vector<std::thread> threads;
        threads.reserve(groups.size());
        for (size_t g = 0; g < groups.size(); g++) {
            threads.push_back(std::thread([&, g] {
                nx_aefix_sink_t sink = { &boxes[g] };
                for (size_t k = 0; k < groups[g].size(); k++) {
                    const int idx = groups[g][k];
                    checks[idx].fn(round_facts.data(), round_facts.size(),
                                   &sink, idx);
                }
            }));
        }
        for (size_t g = 0; g < threads.size(); g++) threads[g].join();

        const size_t before = pile.size();
        for (size_t g = 0; g < boxes.size(); g++)
            pile.insert(pile.end(), boxes[g].begin(), boxes[g].end());

        /* --- derive: 同タイミング。出た導出を全部まとめて 1 回処理する。
               状態ごとに掃引を分けない (掃引の回数が状態の数だけ戻る)。
               材料も位置も番号で引く (走査しない)。 --- */
        std::set<int> touched;                  /* 導出が触った材料 */
        std::vector<char> derived(n_checks, 0); /* 導出したチェック (次の探索に含めない) */
        const size_t end = pile.size();         /* このラウンドで出た行だけ見る */
        for (size_t i = before; i < end; i++) {
            if (pile[i].kind == "quit") {
                /* quit は境界でしか起こさない。結果は同じ行に書く
                   (行を足さない。1 事実 1 行)。 */
                const int pid = std::atoi(pile[i].key.c_str());
                const int rc = nx_aefix_quit_now(pid, NULL, 0);
                pile[i].value = (rc == 0) ? "sent" : "failed";
            } else if (pile[i].kind == "derive") {
                const size_t at = pile[i].check;
                if (at >= n_checks) continue;
                touched.insert(checks[at].material);
                derived[at] = 1;
                /* 導出された事実は kind="derive"。導出したチェックの
                   材料に入る (前提が変わったのはその材料)。 */
                {
                    owned.push_back(std::string(pile[i].key));
                    owned.push_back(std::string(pile[i].value));
                    nx_aefix_fact_t f;
                    f.kind = "derive";
                    f.key = owned[owned.size() - 2].c_str();
                    f.value = owned[owned.size() - 1].c_str();
                    round_facts.push_back(f);
                }
            }
        }

        /* --- 範囲を絞る: 「その先」だけ。
               - derive 元は探索に含めない (同じ問題を 2 回見つけない)
               - 次に残るのは、導出が触った材料に依存するチェック。
                 リスト全体から選ぶ (前のラウンドで外れていたチェックも、
                 その材料が触られたなら「その先」に戻る)
               - 走査そのものが範囲で止まる (権限は広く、走査は狭い) --- */
        std::vector<int> next;
        for (size_t i = 0; i < list.size(); i++) {
            const int idx = list[i];
            if (derived[idx]) continue;                                     /* derive 元 */
            if (!touched.count(checks[idx].material)) continue;             /* 触っていない */
            next.push_back(idx);
        }

        std::fprintf(out, "ROUND\t%d\trange=%zu\tpile+=%zu\tderive=%zu\tnext=%zu\n",
                     round, range.size(), pile.size() - before,
                     std::count(derived.begin(), derived.end(), (char)1),
                     next.size());
        range.swap(next);
    }

    /* --- pile を全部出す。積み上がったまま。消さない。 --- */
    for (size_t i = 0; i < pile.size(); i++)
        std::fprintf(out, "PILE\t%d\t%s\t%s\t%s\n", pile[i].check,
                     pile[i].kind.c_str(), pile[i].key.c_str(),
                     pile[i].value.c_str());

    /* --- 指針: finding の出どころ (チェック位置) ごとに 1 行。
           コード編集は既存の書き手 (bake) か人の手が行う。骨格は書かない。 --- */
    int nfind = 0;
    std::vector<char> guided(n_checks, 0);
    for (size_t i = 0; i < pile.size(); i++) {
        if (pile[i].kind != "finding") continue;
        nfind++;
        const int at = pile[i].check;
        if (at < 0 || (size_t)at >= n_checks || guided[at]) continue;
        guided[at] = 1;
        if (guide && pile[i].check >= 0 &&
            (size_t)pile[i].check < n_guide && guide[pile[i].check])
            std::fprintf(out, "GUIDE\t%d\t%s\n", pile[i].check,
                         guide[pile[i].check]);
    }
    std::fprintf(out, "VERDICT\t%s\tfindings=%d\n",
                 nfind ? "NEEDSFIX" : "CLEAN", nfind);
    return 0;
}
