#!/bin/sh
# Observe a process from the outside and write a REST-like timeline.
#
# Run a command and keep its stdout/stderr beside the observation file:
#   tools/process_observe.sh --run /tmp/run.rest -- command arg ...
# Attach to an existing PID (log paths are optional):
#   tools/process_observe.sh --attach PID /tmp/run.rest [stdout.rest] [stderr.rest] [interval-seconds] [samples]
# `samples` 0 means observe until the process exits or this script is interrupted.

set -u

usage() {
    cat >&2 <<'USAGE'
Usage:
  process_observe.sh --run OUT.rest -- COMMAND [ARG ...]
  process_observe.sh --attach PID OUT.rest [STDOUT.rest] [STDERR.rest] [INTERVAL] [SAMPLES]
USAGE
}

mode=${1-}
case "$mode" in
    --run)
        [ "$#" -ge 4 ] || { usage; exit 2; }
        observation=$2
        shift 2
        [ "$1" = "--" ] || { usage; exit 2; }
        shift
        stdout_log="${observation}.stdout.rest"
        stderr_log="${observation}.stderr.rest"
        : > "$stdout_log" || exit 2
        : > "$stderr_log" || exit 2
        "$@" > "$stdout_log" 2> "$stderr_log" &
        pid=$!
        interval=1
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
sample=0
idle=0
last_out=-1
last_err=-1

append_record() {
    {
        printf 'KIND %s\n' "$1"
        shift
        for field do printf '%s\n' "$field"; done
        printf '###\n'
    } >> "$observation"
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
    append_record sample "UTC $(date -u '+%Y-%m-%dT%H:%M:%SZ')" \
        "PROCESS $process" "ASSESSMENT $assessment" \
        "STDOUT_BYTES $out_size" "STDERR_BYTES $err_size" \
        "NO_OUTPUT_CHANGE_SAMPLES $idle" \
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
        "STDOUT_FILE $stdout_log" "STDERR_FILE $stderr_log"
    exit "$rc"
fi
