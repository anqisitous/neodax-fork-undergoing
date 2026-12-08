#ifndef NX_CMD_H
#define NX_CMD_H

/*
 * nx_cmd — neodax のコマンドを cpp 風の 1 行で打てるようにする入力段。
 *
 * なぜ要るか:
 *   いまは argv[1] の名前 1 個で関数 1 本が決まり、プロセスは 1 コマンドで
 *   終わる。だから「作って・結んで・組んで」を人は何度も打ち直すことになる。
 *
 * 形:
 *   insert closed            ノードを 1 つ作る
 *   insert closed = true     値を置く
 *   link closed -> open      結ぶ
 *   remove closed            消す
 *   a ∥ b ∥ c                並列。先着の返り値だけ返す
 *   ( a ( b ) c )            入れ子
 *
 * 記法:
 *   '(' 1 回開く / '{' 1 回開き閉じる回数を 1 増やす / ')' は 1+増えた回数 閉じる
 *   省略 ('{') は ')' が連続する所にだけ効く。')' が離れている所では使えない。
 *
 * 実行:
 *   既存の nx_cli_dispatch_public をそのまま呼ぶ。新しい実行器は作らない。
 *   '--' は構文に使わない。語の位置だけで意味が決まる。
 */

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 空白で語に切る。引用符 ' ' の中は 1 語。 */
int  nx_cmd_split(const char *line, char ***out, int *n);
void nx_cmd_free(char **w, int n);

/* '∥' で並列の単位に分ける。1 個なら並列でない。 */
int nx_cmd_block(const char *line, char ***out, int *n);

/* 語 → 既存コマンドの argv。'--' を書かせないための対応表はここ 1 か所だけ。
   知らない語は、そのまま argv として渡す (既存コマンドは今までどおり動く)。 */
int nx_cmd_build(const char *block, char ***argv, int *argc);

/* 入れ子の数え上げ。
   戻り値: 0 釣り合う / -1 閉じすぎ / -2 閉じ足りない / -3 省略の誤用 */
int nx_cmd_paren(const char *s);

/* 1 行を実行する。
   並列は「一番早く返ったもの」だけ返し、残りは log に 1 行ずつ流す。 */
int nx_cmd_run(const char *line, FILE *out, FILE *log);

/* 1 行 1 コマンドのファイルを上から順に。rc != 0 で止め、行番号を返す。 */
int nx_cmd_file(const char *path, FILE *out, FILE *log);

#ifdef __cplusplus
}
#endif

#endif /* NX_CMD_H */
