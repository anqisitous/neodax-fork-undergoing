// nx_case_ae.cpp — ae の案件リスト。この 1 ファイルに全部並べる (要件 2 章)。
//
// 名前は持たない。位置が id。散らさない: 散らすと「どの順で試したか」が
// 読めなくなり、個別対応がリストの差分でできなくなる。
// 順序は「安全なものから」。最初の案件が「元のアプリには触らない」を継ぐ
// (nx_appfix_flow.cpp の作法)。
//
// チェックは観測だけ。状態の型は持たない。書くことはしない
// (derive 行で要請し、実行は骨格がラウンドの境界で行う)。
// 扱える対象の事実が無ければ、何も出さずに黙る (applicable の「扱えない」)。

#include "nx_aefix.hpp"

#include <cstring>

namespace {

/* 材料。同じ番号 = オーバーヘッド (順に置く)。違う番号 = 並列。
   材料 = 「読む事実の集合」。前提が一緒に変わるものを 1 つにする。 */
enum {
    M_FORK = 0,      /* fork の所在と、その中身の事実 (fs.app / fs.bin) */
    M_LOG,           /* ae のログ行 (log.ae) */
    M_PROC,          /* ae プロセス (proc.ae) */
    M_SELF           /* エラーフィックスコマンド自身 (self.aefix) */
};

/* 案件 0: fork の所在。fs.app の事実を読む。 */
void ck_fork_present(const nx_aefix_fact_t *f, size_t n,
                     nx_aefix_sink_t *s, int pos) {
    for (size_t i = 0; i < n; i++) {
        if (std::strcmp(f[i].kind, "fs.app") != 0) continue;
        if (std::strcmp(f[i].key, "fork") == 0 &&
            std::strcmp(f[i].value, "1") != 0)
            nx_aefix_sink_add(s, pos, "finding", "fork",
                              "fork が見つからない");
    }
}

/* 案件 1: ライセンス分岐の跡。fs.bin の事実を読む。
   fork と同じ材料 (fork の中身の前提を共有する) なのでオーバーヘッド。
   骨格が同じ組に入れて順に置く。license の事実が無ければ黙る。 */
void ck_license_patch(const nx_aefix_fact_t *f, size_t n,
                      nx_aefix_sink_t *s, int pos) {
    for (size_t i = 0; i < n; i++) {
        if (std::strcmp(f[i].kind, "fs.bin") != 0) continue;
        if (std::strcmp(f[i].key, "license") == 0 &&
            std::strcmp(f[i].value, "patched") != 0)
            nx_aefix_sink_add(s, pos, "finding", "license", f[i].value);
    }
}

/* 案件 2: サインインを要求したログ行。log.ae を読む。
   根拠はそのログ自身が書いた行だけ (nx_case.cpp の LogFacts と同じ取り方)。 */
void ck_signlog(const nx_aefix_fact_t *f, size_t n,
                nx_aefix_sink_t *s, int pos) {
    for (size_t i = 0; i < n; i++) {
        if (std::strcmp(f[i].kind, "log.ae") != 0) continue;
        if (std::strstr(f[i].value, "GetAccessToken : Failed") ||
            std::strstr(f[i].value, "ShouldCheckLicense"))
            nx_aefix_sink_add(s, pos, "finding", "signin", f[i].key);
    }
}

/* 案件 3: ae プロセスが黙っている。proc.ae を読む。
   待ち時間は測らない。応答の事実が無いなら、待てないという事実なので
   すぐ落とすよう要請する (quit は骨格が境界で行う)。 */
void ck_proc_hang(const nx_aefix_fact_t *f, size_t n,
                  nx_aefix_sink_t *s, int pos) {
    for (size_t i = 0; i < n; i++) {
        if (std::strcmp(f[i].kind, "proc.ae") != 0) continue;
        if (std::strcmp(f[i].key, "pid") != 0 ||
            std::strcmp(f[i].value, "0") == 0) continue;
        bool responsive = false;
        for (size_t j = 0; j < n; j++)
            if (std::strcmp(f[j].kind, "proc.ae") == 0 &&
                std::strcmp(f[j].key, "responsive") == 0)
                responsive = std::strcmp(f[j].value, "1") == 0;
        if (responsive) continue;
        /* 導出: このプロセスの前提 (proc.ae) が変わる。次のラウンドの
           探索範囲は「その先」だけになり、derive 元 (この案件) は
           含まれない。 */
        nx_aefix_sink_add(s, pos, "derive", "proc.ae", "quit-pending");
        /* quit は 1 行。key = pid、value は骨格が境界で結果に書き戻す。 */
        nx_aefix_sink_add(s, pos, "quit", f[i].value, "pending");
    }
}

/* 案件 4: エラーフィックスコマンド自身。self.aefix の事実を読む。
   エラーフィックスコマンドの fix にも、この同じリストを使う。
   特別な経路は作らない。 */
void ck_aefix_self(const nx_aefix_fact_t *f, size_t n,
                   nx_aefix_sink_t *s, int pos) {
    for (size_t i = 0; i < n; i++) {
        if (std::strcmp(f[i].kind, "self.aefix") != 0) continue;
        if (std::strcmp(f[i].key, "sink_sites") == 0 &&
            std::strcmp(f[i].value, "1") != 0)
            nx_aefix_sink_add(s, pos, "finding", "sink_sites",
                              "pile への追加箇所が 1 つでない");
        if (std::strcmp(f[i].key, "list_files") == 0 &&
            std::strcmp(f[i].value, "1") != 0)
            nx_aefix_sink_add(s, pos, "finding", "list_files",
                              "案件を複数ファイルに散らさない");
        if (std::strcmp(f[i].key, "state_types") == 0 &&
            std::strcmp(f[i].value, "0") != 0)
            nx_aefix_sink_add(s, pos, "finding", "state_types",
                              "状態の型を作らない (チェック関数で確かめる)");
    }
}

} // namespace

/* リスト。順序 = 安全な順。名前は無い。位置が id。
   案件 0 と 1 は同じ材料 (M_FORK) → オーバーヘッド。順に置かれる。
   案件 2, 3, 4 は材料が違う → 並列に回る。 */
static const nx_aefix_check_t kAeChecks[] = {
    { M_FORK, ck_fork_present  },
    { M_FORK, ck_license_patch },
    { M_LOG,  ck_signlog       },
    { M_PROC, ck_proc_hang     },
    { M_SELF, ck_aefix_self    },
};

/* 指針。チェックの位置と同じ順。骨格はここを引用するだけで書かない。 */
static const char *const kAeGuides[] = {
    "fix --path (nx_appfix_make) で fork を作る。元のアプリには触らない",
    "fix --path で fork を作り直す (ShouldCheckLicense を ret 0 に)",
    "ログの出所を確かめ、fork 側の署名を codesign --verify で確かめる",
    "待たずに落とした。次の観測で応答を確かめる",
    "aefix_plan.md の 10 章 (やらないこと) を読み直す",
};

extern "C" size_t nx_case_ae_list(const nx_aefix_check_t **out_checks,
                                  const char *const **out_guide) {
    if (out_checks) *out_checks = kAeChecks;
    if (out_guide)  *out_guide  = kAeGuides;
    return sizeof(kAeChecks) / sizeof(kAeChecks[0]);
}
