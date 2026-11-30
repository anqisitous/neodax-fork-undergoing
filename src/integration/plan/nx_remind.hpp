// nx_remind.hpp — 覚えておく原理 (reminder) を、状況ごとに要件へ膨らませる。
//
// 保存するのは「毎回同じと分かっている性質」だけ。手順は保存しない。
// 手順を保存すると、新しい状況に古い手順を当てることになり、
// 差分を見落としたまま前に進む (これが一番まずい)。
//
// 置き場所: ~/.neodax/reminders.tsv
//   1 行 1 原理。列は
//     name   原理の名前
//     key    この状況で差し替える変数 (k=v,k=v,…)
//     goal   膨らませたあとの goal 行
//     step   膨らませたあとの step 行 (複数可)
//   行内の ${名前} を、呼ぶ側が渡した k=v で置き換える。
#pragma once

#include <cstdio>

#ifdef __cplusplus
extern "C" {
#endif

/* 原理を保存する。既に同名があれば置き換える。0=成功。 */
int nx_remind_save(const char *name, const char *keys, const char *body, FILE *out);

/* 保存した原理を、overrides (k=v,k=v) で膨らませて spec 断片として返す。
   見つからなければ空。out は表示用。 */
const char *nx_remind_expand(const char *name, const char *overrides, FILE *out);

/* 保存済みの原理を一覧する。 */
int nx_remind_list(FILE *out);

#ifdef __cplusplus
}
#endif
