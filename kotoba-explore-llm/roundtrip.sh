#!/bin/sh
# roundtrip.sh — codewars の往復の巡。目録 (roundtrip.tsv) の 1 行ずつ、
# 日本語 → gate 段 → cpp → 動かして既知の値と比べ、戻りを explain で日本語に訳す。
# 訳し方・分け方・手直しの方向はすべて表 (jp2cpp/jp2gate/jp2prose/verdicts) が持ち、
# この巡は既存の解釈器をつなぐだけ。結果は roundtrip_result.tsv に残す。
cd "$(dirname "$0")" || exit 1

RESULT=roundtrip_result.tsv
: > "$RESULT" || exit 1

tail -n +2 roundtrip.tsv | while IFS='	' read -r name jp expect; do
    [ -z "$name" ] && continue
    case "$name" in \#*) continue ;; esac
    ./essay --to-cpp "$jp" --circuit >/dev/null 2>&1
    rc=$?
    if [ $rc -ne 0 ]; then
        printf '%s\t%s\t訳せない文が残る\t表に型を足す (verdicts.tsv)\n' "$name" "不通 rc=$rc" >> "$RESULT"
        continue
    fi
    if ! c++ -std=c++17 -O2 -Wall to_cpp.cpp -o /tmp/rt_bin 2>/tmp/rt_err; then
        printf '%s\t%s\tcpp が組めない\t%s\n' "$name" "compile ng" "$(tail -1 /tmp/rt_err)" >> "$RESULT"
        continue
    fi
    out=$(/tmp/rt_bin 2>/dev/null | head -1)
    if [ "$out" = "$expect" ]; then
        printf '%s\t%s\t不通 0 で値が合う\tその版を残す\n' "$name" "out=$out" >> "$RESULT"
    else
        printf '%s\t%s\t値が例示と合わない\t入口の式の前に選択の比較の向きを確かめる (verdicts.tsv)\n' "$name" "out=$out want=$expect" >> "$RESULT"
    fi
    ./essay --explain to_cpp.cpp >/dev/null 2>&1   # 戻り: cpp → 日本語
done

echo "== 往復の結果 (roundtrip_result.tsv)"
cat "$RESULT"
