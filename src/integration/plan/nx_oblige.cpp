// nx_oblige.cpp — 目的から手順を導き、観測の形の義務で検証する
//
// 評価関数 (点数) を持たない。点数は「なぜこの手順か」を言えず、
// 重みを足した分だけ目的とずれる。ここでは目的 (intent) を観測に落とし、
// 手順は前から試して、最初に全義務を満たしたものを採る。
//
// 観測 (実体 / 参照 / 重複) は nx_residual を 1 回辿った結果を使う。
// 状態の読み方は 1 箇所 (nx_residual) に固定し、ここでは判定だけを書く。

#include "nx_oblige.hpp"
#include "nx_residual.hpp"

#include <cstdlib>
#include <cstring>

namespace {

/* 手順の表。導出順に並ぶ (点数順ではない)。 */
const nx_move_t kMoves[] = {
    { "prune",     "残滓を 1 段で除く (残すのは生きている実体)",      1, 1, 0, 0, 0, 0 },
    { "normalize", "id を実体に合わせてから、重複を 1 つに寄せる (id を書き換える)", 1, 1, 0, 0, 0, 0 },
    { "live-sync", "永続層はそのまま、稼働中ストアを同じ値にそろえる",  1, 0, 1, 0, 0, 0 },
    { nullptr, nullptr, 0, 0, 0, 0, 0, 0 }
};

/* 手順を適用した後の状態 (メモリ上だけ。状態は書かない)。 */
struct Outcome {
    size_t kept;        /* 残る実体の index             */
    std::vector<int> dangling; /* 残るのに参照が切れている実体 */
    std::vector<int> dup;      /* 残るのに重複している実体      */
    int    drops;
    int    renames;
};

std::string canon_after(const nx_residual_entity_t &e, int normalize) {
    if (!normalize) return e.canonical;
    /* normalize: id を実体 (owner) に合わせる。同じ owner は同じ正準になる。 */
    std::string s = e.kind;
    s += "|";
    if (e.has_owner) { s += "owner:"; s += e.owner_env; s += "/"; s += e.owner_thread; }
    else s += "none";
    return s;
}

int id_after(std::string *out, const nx_residual_entity_t &e, int normalize) {
    if (!normalize) { *out = e.id; return 0; }
    if (e.has_owner) { *out = std::string(e.owner_env) + "/" + e.owner_thread; return 1; }
    *out = e.id;
    return 0;
}

void apply(const nx_residual_map_t &m, const char *id, Outcome *o) {
    const int prune = std::strcmp(id, "prune") == 0;
    const int normalize = std::strcmp(id, "normalize") == 0;
    std::vector<int> drop(m.n_tabs, 0);
    if (prune) {
        int *stale = nullptr;
        int n_stale = nx_residual_stale_indices(&m, &stale);
        for (int i = 0; i < n_stale; i++) drop[stale[i]] = 1;
        std::free(stale);
    }
    std::vector<std::string> canon(m.n_tabs), ident(m.n_tabs);
    std::vector<int> seen;
    for (size_t i = 0; i < m.n_entities; i++) {
        const nx_residual_entity_t &e = m.entities[i];
        canon[i] = canon_after(e, normalize);
        o->renames += id_after(&ident[i], e, normalize);
        if (!drop[i]) o->kept++;
        else o->drops++;
    }
    if (normalize) {
        /* 同じ正準は 1 つだけ残す (先頭)。 */
        for (size_t i = 0; i < m.n_entities; i++) {
            if (drop[i]) continue;
            int dup = 0;
            for (size_t j = 0; j < m.n_entities; j++) {
                if (j == i || drop[j]) continue;
                if (j < i && canon[j] == canon[i]) { drop[i] = 1; o->drops++; o->kept--; dup = 1; break; }
            }
            if (dup) continue;
        }
    }
    /* 残る実体のうち、参照が切れているもの / 重複しているもの。 */
    for (size_t i = 0; i < m.n_entities; i++) {
        if (drop[i]) continue;
        const nx_residual_entity_t &e = m.entities[i];
        if (e.has_owner && !e.owner_resolved) { o->dangling.push_back((int)i); continue; }
        for (size_t j = 0; j < m.n_entities; j++) {
            if (j == i || drop[j]) continue;
            if (canon[j] == canon[i]) { o->dup.push_back((int)i); break; }
        }
    }
}

/* 1 つの義務を、手順の結果 (観測の形) で判定する。 */
void judge(const nx_residual_map_t &m, const Outcome &o, const nx_move_t &s,
           const nx_intent_t &it, int live_reached, int user_only, nx_obligation_t *ob) {
    ob->waived = 0;
    ob->reason[0] = 0;
    if (std::strcmp(it.name, "alive") == 0) {
        if (m.n_entities == 0) {
            ob->waived = 1;
            std::snprintf(ob->reason, sizeof ob->reason, "状態に実体が無い (観測できない)");
            return;
        }
        if (o.dangling.size() >= m.n_entities) {
            ob->waived = 1;
            std::snprintf(ob->reason, sizeof ob->reason,
                          "%s の後も、残る実体に owner への参照が 1 つも無い", s.id);
            return;
        }
        ob->why_ok = "owner を持つ実体が残る (状態ファイルから観測)";
        return;
    }
    if (std::strcmp(it.name, "no-dangling") == 0) {
        if (s.needs_live && live_reached != 1) {
            ob->waived = 1;
            std::snprintf(ob->reason, sizeof ob->reason,
                          "%s は参照を除いていない", s.id);
            return;
        }
        if (!o.dangling.empty()) {
            ob->waived = 1;
            std::snprintf(ob->reason, sizeof ob->reason,
                          "%s を適用しても所有者不明の参照が %zu 件残る", s.id, o.dangling.size());
            return;
        }
        ob->why_ok = "参照はすべて状態内の実体へ解決する (状態ファイルから観測)";
        return;
    }
    if (std::strcmp(it.name, "unique") == 0) {
        if (!o.dup.empty()) {
            ob->waived = 1;
            std::snprintf(ob->reason, sizeof ob->reason,
                          "%s を適用しても同じ正準の実体が %zu 件残る", s.id, o.dup.size());
            return;
        }
        ob->why_ok = "同じ正準の実体は 1 つ (状態ファイルから観測)";
        return;
    }
    if (std::strcmp(it.name, "preserved") == 0) {
        if (s.drops > 0 && o.drops > 0) {
            /* 残す実体は owner を持つもの。消すのは owner の無い実体。 */
            ob->waived = 1;
            std::snprintf(ob->reason, sizeof ob->reason,
                          "%s は %d 件を消す (残す実体は消さないこと)", s.id, o.drops);
            return;
        }
        ob->why_ok = "残す実体 (owner を持つ) は消していない";
        return;
    }
    if (std::strcmp(it.name, "live") == 0) {
        if (!s.needs_live) {
            ob->waived = 1;
            std::snprintf(ob->reason, sizeof ob->reason,
                          "%s は永続層だけ書く手順で、稼働中ストアに届かない (次の persist で戻る)",
                          s.id);
            return;
        }
        if (live_reached != 1) {
            ob->waived = 1;
            std::snprintf(ob->reason, sizeof ob->reason,
                          "%s は稼働中ストアの観測がまだ無い (needs-user)", s.id);
            return;
        }
        ob->why_ok = "稼働中ストアの観測と一致した";
        return;
    }
    /* 知らない目的は成就したと偽らない。 */
    ob->waived = 1;
    std::snprintf(ob->reason, sizeof ob->reason, "「%s」は判定できない目的 (unreachable)", it.name);
    (void)user_only;
    (void)m;
}

} // namespace

extern "C" int nx_oblige_resolve(const char *given, const nx_intent_t **out, int *n) {
    if (!out || !n) return -1;
    static const nx_intent_t kDefault[] = {
        { "alive",       NX_CRED_USER },
        { "no-dangling", NX_CRED_USER },
        { "unique",      NX_CRED_USER },
    };
    /* 名前はここで切って写す。渡された文字列を指したままだと、
       "a,b" が 1 つの名前として比較され、順番を変えると判定も変わる。 */
    static char name_buf[8][48];
    static nx_intent_t named[8];
    if (!given || !*given) {
        *out = kDefault;
        *n = (int)(sizeof kDefault / sizeof kDefault[0]);
        return 0;
    }
    /* named: "live" だけなら既定 + live。それ以外は集合そのもの。 */
    int n_named = 0;
    const char *p = given;
    int only_live = 1;
    while (*p && n_named < 8) {
        while (*p == ',' || *p == ':' || *p == ' ') p++;
        if (!*p) break;
        const char *b = p;
        while (*p && *p != ',' && *p != ':' && *p != ' ') p++;
        size_t len = (size_t)(p - b);
        if (len != 4 || std::strncmp(b, "live", 4) != 0) only_live = 0;
        if (len >= sizeof name_buf[0]) len = sizeof name_buf[0] - 1;
        std::memcpy(name_buf[n_named], b, len);
        name_buf[n_named][len] = 0;
        named[n_named].name = name_buf[n_named];
        named[n_named].credit = NX_CRED_USER;
        n_named++;
    }
    if (only_live) {
        static nx_intent_t base[8];
        base[0] = kDefault[0]; base[1] = kDefault[1]; base[2] = kDefault[2];
        base[3] = named[0];
        *out = base; *n = 4;
        return 0;
    }
    *out = named;
    *n = n_named;
    return 0;
}

extern "C" int nx_oblige_moves(const char *state_json, nx_move_t *out, int cap) {
    if (!out || cap <= 0) return 0;
    nx_residual_map_t m;
    if (!state_json || nx_residual_collect(state_json, &m) != 0) return 0;
    int n = 0;
    for (int i = 0; kMoves[i].id && n < cap; i++) {
        nx_move_t s = kMoves[i];
        Outcome o{};
        apply(m, s.id, &o);
        s.preserved = (int)o.kept;
        s.drops = o.drops;
        s.renames = o.renames;
        out[n++] = s;
    }
    nx_residual_free(&m);
    return n;
}

extern "C" int nx_oblige_check(const char *state_json, const nx_intent_t *intents,
                                int n_intent, const nx_move_t *st,
                                int live_reached, int user_only, nx_plan_t *out) {
    if (!out || !st) return -1;
    std::memset(out, 0, sizeof *out);
    nx_residual_map_t m{};
    if (!state_json || nx_residual_collect(state_json, &m) != 0) return -1;
    Outcome o{};
    apply(m, st->id, &o);
    nx_obligation_t *ob = (nx_obligation_t *)std::calloc((size_t)n_intent + 3, sizeof *ob);
    int n = 0;
    for (int i = 0; i < n_intent; i++) {
        ob[n].name = intents[i].name;
        ob[n].why_ok = nullptr;
        judge(m, o, *st, intents[i], live_reached, user_only, &ob[n]);
        n++;
    }
    /* UX の義務は目的と独立に付く (UX 観点で手順が少ないものを選ぶため)。 */
    ob[n].name = "ux.user-only";
    if (user_only) ob[n].why_ok = "ユーザーの操作とファイルだけで足りる (agent は操作しない)";
    else {
        ob[n].waived = 1;
        std::snprintf(ob[n].reason, sizeof ob[n].reason, "agent の代行操作を許している (needs-user)");
    }
    n++;
    ob[n].name = "ux.one-pass";
    if (st->writes > 1) {
        ob[n].waived = 1;
        std::snprintf(ob[n].reason, sizeof ob[n].reason, "%d 回書く (1 段にまとめられない)", st->writes);
    } else ob[n].why_ok = "書き込みは 1 回";
    n++;
    ob[n].name = "ux.no-reload";
    ob[n].why_ok = "reload / 再起動 / kill を含まない";
    n++;
    out->intent = nullptr;
    out->id = st->id;
    out->steps = st->steps;
    out->writes = st->writes;
    out->obl = ob;
    out->n_obl = n;
    out->ok = 1;
    for (int i = 0; i < n; i++) if (ob[i].waived) out->ok = 0;
    nx_residual_free(&m);
    return out->ok ? 0 : 1;
}

extern "C" void nx_oblige_free(nx_plan_t *p) {
    if (!p) return;
    std::free(p->obl);
    p->obl = nullptr;
    p->n_obl = 0;
}

extern "C" int nx_oblige_search(const char *state_json, const nx_intent_t *intents,
                                 int n_intent, int live_reached, int user_only,
                                 nx_plan_t *out, nx_candidate_t *trace,
                                 int *n_trace, int cap) {
    if (!out) return -1;
    nx_move_t st[8];
    int ns = nx_oblige_moves(state_json, st, 8);
    if (ns <= 0) { std::memset(out, 0, sizeof *out); return -1; }
    int nt = 0;
    nx_plan_t best;
    std::memset(&best, 0, sizeof best);
    int best_hit = -1;
    for (int i = 0; i < ns; i++) {
        nx_plan_t p;
        int rc = nx_oblige_check(state_json, intents, n_intent, &st[i], live_reached, user_only, &p);
        int hit = 0;
        for (int k = 0; k < p.n_obl; k++) if (!p.obl[k].waived) hit++;
        if (trace && nt < cap) {
            trace[nt].id = st[i].id;
            trace[nt].tried = 1;
            trace[nt].ok = p.ok;
            trace[nt].why[0] = 0;
            for (int k = 0; k < p.n_obl; k++) {
                if (!p.obl[k].waived) continue;
                size_t l = std::strlen(trace[nt].why);
                std::snprintf(trace[nt].why + l, sizeof trace[nt].why - l, "%s%s: %s",
                              l ? "; " : "", p.obl[k].name, p.obl[k].reason);
            }
        }
        nt++;
        if (rc == 0) { nx_oblige_free(&best); best = p; best_hit = hit; best.intent = "ok"; break; }
        if (hit > best_hit) { nx_oblige_free(&best); best = p; best_hit = hit; }
        else nx_oblige_free(&p);
    }
    *out = best;
    if (n_trace) *n_trace = nt;
    return out->ok ? 0 : 1;
}

extern "C" int nx_oblige_dump(const nx_plan_t *p, const nx_candidate_t *trace,
                               int n_trace, FILE *out) {
    if (!out) out = stdout;
    if (!p) return -1;
    for (int i = 0; i < p->n_obl; i++) {
        const nx_obligation_t &o = p->obl[i];
        std::fprintf(out, "OBLIGATION\t%s\t%s\t%s\t%s\n", o.name,
                     o.waived ? "waived" : "met", o.waived ? o.reason : (o.why_ok ? o.why_ok : ""),
                     p->id ? p->id : "-");
    }
    for (int i = 0; i < n_trace; i++)
        std::fprintf(out, "SEARCH\t%s\t%s\t%s\n", trace[i].id,
                     trace[i].ok ? "adopted" : "rejected",
                     trace[i].ok ? "all obligations met" : trace[i].why);
    /* 成就していないときは手順名を出さない (「採った」と読まれないように)。 */
    std::fprintf(out, "VERDICT\t%s\tplan=%s\tsteps=%d\twrites=%d\n",
                 p->ok ? "OK" : "UNRESOLVED",
                 p->ok && p->id ? p->id : "-", p->ok ? p->steps : 0, p->ok ? p->writes : 0);
    return p->ok ? 0 : 1;
}
