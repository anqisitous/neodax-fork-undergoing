#!/usr/bin/env bash
#
# github.sh - 1 本で clone も commit/push もやる
#
#   bash scripts/github.sh [MSG]          呼び出した場所のリポジトリを add/commit/push
#   bash scripts/github.sh clone URL [先] URL を clone (先は省略でカレントに作る)
#
#   URL に https://github.com/<org>/<repo>.git を渡すと、キーチェーンの
#   資格情報からユーザー名を探して https://<user>@github.com/... に
#   埋め込む (アカウントを URL で固定する。未登録なら聞かれる)。
#
set -euo pipefail

cmd=${1:-提出}

if [ "$cmd" = clone ]; then
    [ $# -ge 2 ] || { echo "使い方: github.sh clone <URL> [先]" >&2; exit 1; }
    url=$2 dir=${3:-}
    # URL のホストに対応するキーチェーンのユーザー名を取って埋め込む
    host=$(printf '%s' "$url" | sed -n 's#.*//\([^/]*\)github.com.*#github.com#p')
    user=$(printf 'protocol=https\nhost=%s\n\n' "${host:-github.com}" \
        | git credential fill 2>/dev/null | sed -n 's/^username=//p' | head -1)
    case $url in
        https://github.com/*)
            [ -n "$user" ] && url="https://$user@${url#https://}" ;;
    esac
    echo "==> git clone $url"
    if [ -n "$dir" ]; then git clone "$url" "$dir"; else git clone "$url"; fi
    echo "==> 完了"
    exit 0
fi

# ---- commit / push (呼び出した場所のリポジトリを対象にする) ----
git rev-parse --show-toplevel >/dev/null || { echo "git リポジトリの外です" >&2; exit 1; }

msg=$cmd
echo "==> git add -A"
git add -A

if git diff --cached --quiet; then
    echo "==> ステージされた変更なし: commit / push を省略します"
    exit 0
fi

echo "==> git commit -m \"$msg\""
git commit -m "$msg"

echo "==> git push origin HEAD"
git push origin HEAD

echo "==> 完了: $(git log --oneline -1)"
