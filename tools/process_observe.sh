#!/bin/sh
# Observe a process from the outside and write a REST-like timeline.
#
# Run a command and keep its stdout/stderr beside the observation file:
#   tools/process_observe.sh --run /tmp/run.rest -- command arg ...
# Attach to an existing PID (log paths are optional):
#   tools/process_observe.sh --attach PID /tmp/run.rest [stdout.rest] [stderr.rest] [interval-seconds] [samples]
# `samples` 0 means observe until the process exits or this script is interrupted.
#
# 走査 (高速走査の局面は実測時間で比べる。見積りは書かない):
#   tools/process_observe.sh --scan /tmp/run.rest.idx.tsv [KIND]        … hex 索引を走査
#   tools/process_observe.sh --scan-rest /tmp/run.rest [KIND]           … 生の .rest を走査
# 実行時に <obs>.idx.tsv を同じ場所へ添える。1 行 1 記録:
#   UTC_MS  ELAPSED_MS  KIND  hex(残りの欄を ; でつないだ列)
# 1 行 1 単位・列は hex (プロセス名・コマンドの空白や改行で壊れない)。
# 走査はどちらもありの 1 本ずつ。どちらが速いかは --scan / --scan-rest の
# 実測 (ms) が言い、私が決めない。判定へ渡すのは logscan / vibe --judge。

set -u

now_ms() {
    # 壁時計のミリ秒。perl があれば実測、無ければ秒×1000 (刻みは正直に書く)。
    if command -v perl >/dev/null 2>&1; then
        perl -MTime::HiRes=time -e 'printf "%d", time()*1000'
    else
        printf '%s000' "$(date +%s)"
    fi
}

hex_of() {
    # 小文字 hex。行構造 (TAB・改行) を守るための変換。
    printf '%s' "$1" | od -An -tx1 | tr -d ' \n'
}

usage() {
    cat >&2 <<'USAGE'
Usage:
  process_observe.sh --run OUT.rest [INTERVAL] -- COMMAND [ARG ...]
  process_observe.sh --attach PID OUT.rest [STDOUT.rest] [STDERR.rest] [INTERVAL] [SAMPLES]
  process_observe.sh --scan OUT.rest.idx.tsv [KIND]
  process_observe.sh --scan-rest OUT.rest [KIND]
USAGE
}

# ---- 走査 1: hex 索引 (列は 1 行 1 記録。KIND は第 3 欄の字列比較) ----
# 5 回走らせて速い方を実測にする (1 回だと他処理の揺れを実測と書くことになる)。
scan_hex() {
    idx=${1:-}
    want=${2-}
    [ -n "$idx" ] && [ -f "$idx" ] || { echo "索引が無い: $idx" >&2; return 2; }
    best=-1
    records=0
    i=0
    while [ $i -lt 5 ]; do
        t0=$(now_ms)
        if [ -n "$want" ]; then
            records=$(awk -F'	' -v k="$want" '$3==k{n++} END{print n+0}' "$idx")
        else
            records=$(wc -l < "$idx" | tr -d '[:space:]')
        fi
        t=$(($(now_ms) - t0))
        [ $best -lt 0 ] && best=$t
        [ $t -lt $best ] && best=$t
        i=$((i + 1))
    done
    printf 'SCAN\tmode=hex\tfile=%s\trecords=%s\tms=%s (5回の実測の最速)\n' "$idx" "$records" "$best"
}

# ---- 走査 2: 生の .rest (KIND 行 + ### 終端の塊を順に読む) ----
scan_rest() {
    obs=${1:-}
    want=${2-}
    [ -n "$obs" ] && [ -f "$obs" ] || { echo "観測ファイルが無い: $obs" >&2; return 2; }
    best=-1
    records=0
    i=0
    while [ $i -lt 5 ]; do
        t0=$(now_ms)
        records=$(awk -v k="$want" '
            /^KIND /{kind=substr($0,6); hit=(k==""||kind==k)}
            /^###/{if(hit)n++}
            END{print n+0}' "$obs")
        t=$(($(now_ms) - t0))
        [ $best -lt 0 ] && best=$t
        [ $t -lt $best ] && best=$t
        i=$((i + 1))
    done
    printf 'SCAN\tmode=rest\tfile=%s\trecords=%s\tms=%s (5回の実測の最速)\n' "$obs" "$records" "$best"
}

case "${1-}" in
    --scan)      shift; scan_hex "${1-}" "${2-}"; exit $? ;;
    --scan-rest) shift; scan_rest "${1-}" "${2-}"; exit $? ;;
esac

mode=${1-}
case "$mode" in
    --run)
        [ "$#" -ge 4 ] || { usage; exit 2; }
        observation=$2
        shift 2
        # 間隔を置ける: --run OUT.rest 0.05 -- CMD (既定 1 秒。attach と同じ意味)
        interval=1
        case "${1-}" in
            ''|*[!0-9.]*|0|0.0) ;;
            *) interval=$1; shift ;;
        esac
        [ "$1" = "--" ] || { usage; exit 2; }
        shift
        stdout_log="${observation}.stdout.rest"
        stderr_log="${observation}.stderr.rest"
        : > "$stdout_log" || exit 2
        : > "$stderr_log" || exit 2
        "$@" > "$stdout_log" 2> "$stderr_log" &
        pid=$!
        max_samples=0
        mode_label=run
        ;;
    --attach)
        [ "$#" -ge 3 ] || { usage; exit 2; }
        pid=$2
        observation=$3
        stdout_log=${4-}
        stderr_log=${5-}
        interval=${6-1}
        max_samples=${7-0}
        mode_label=attach
        case "$pid" in *[!0-9]*|'') echo "PID must be numeric" >&2; exit 2;; esac
        case "$interval" in ''|*[!0-9.]*|0) echo "INTERVAL must be positive" >&2; exit 2;; esac
        case "$max_samples" in *[!0-9]*|'') echo "SAMPLES must be a non-negative integer" >&2; exit 2;; esac
        ;;
    *) usage; exit 2;;
esac

: > "$observation" || exit 2
idx_file="$observation.idx.tsv"
: > "$idx_file" || exit 2
sample=0
idle=0
last_out=-1
last_err=-1
t_start=$(now_ms)

# 1 記録を 2 つの形へ書く: .rest は人が読むため、idx.tsv は走査のため。
# もとは 1 回の受け取りで、書き出す先だけ分ける (中身を 2 回書かない)。
append_record() {
    kind=$1
    shift
    now=$(now_ms)
    elapsed=$(($now - t_start))
    {
        printf 'KIND %s\n' "$kind"
        printf 'UTC_MS %s\n' "$now"
        printf 'ELAPSED_MS %s\n' "$elapsed"
        for field do printf '%s\n' "$field"; done
        printf '###\n'
    } >> "$observation"
    joined=""
    for field do
        [ -n "$joined" ] && joined="$joined;$field" || joined=$field
    done
    printf '%s	%s	%s	%s\n' "$now" "$elapsed" "$kind" "$(hex_of "$joined")" >> "$idx_file"
}

file_size() {
    if [ -n "$1" ] && [ -f "$1" ]; then wc -c < "$1" | tr -d '[:space:]'
    else printf '0'
    fi
}

append_record start "MODE $mode_label" "PID $pid" "INTERVAL_SECONDS $interval"
while :; do
    process=$(ps -p "$pid" -o pid=,etime=,state=,%cpu=,%mem=,command= 2>/dev/null || true)
    if [ -z "$process" ]; then
        append_record process_exit "PID $pid" "SAMPLES $sample"
        break
    fi

    out_size=$(file_size "$stdout_log")
    err_size=$(file_size "$stderr_log")
    if [ "$out_size" = "$last_out" ] && [ "$err_size" = "$last_err" ]; then
        idle=$((idle + 1))
    else
        idle=0
    fi
    set -- $process
    proc_state=${3-unknown}
    case "$proc_state" in
        R*) assessment=running;;
        U*) assessment=uninterruptible-wait;;
        S*)
            if [ "$idle" -ge 5 ]; then
                assessment=sleeping-with-no-output
            else
                assessment=sleeping
            fi
            ;;
        *) assessment=state-needs-review;;
    esac
    append_record sample \
        "ASSESSMENT $assessment" \
        "STDOUT_BYTES $out_size" \
        "STDERR_BYTES $err_size" \
        "NO_OUTPUT_CHANGE_SAMPLES $idle" \
        "PROCESS $process" \
        "NOTE sleeping-with-no-output can be a normal wait; inspect the process output and open resources before calling it stuck"
    sample=$((sample + 1))
    last_out=$out_size
    last_err=$err_size

    if [ "$max_samples" -gt 0 ] && [ "$sample" -ge "$max_samples" ]; then
        append_record observation_limit "SAMPLES $sample" "PID $pid"
        break
    fi
    sleep "$interval"
done

if [ "$mode_label" = run ]; then
    wait "$pid"
    rc=$?
    append_record command_exit "PID $pid" "EXIT_CODE $rc" \
        "ELAPSED_TOTAL_MS $(($(now_ms) - t_start))" \
        "STDOUT_FILE $stdout_log" "STDERR_FILE $stderr_log" \
        "IDX_FILE $idx_file"
    exit "$rc"
fi

append_record attach_end "SAMPLES $sample" "PID $pid" \
    "ELAPSED_TOTAL_MS $(($(now_ms) - t_start))" "IDX_FILE $idx_file"
