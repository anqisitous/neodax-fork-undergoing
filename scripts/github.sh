#!/usr/bin/env bash
#
# github.sh - 1 本で clone も commit/push もやる
#
# github.sh を自身でcommit & push する
#
#   bash scripts/github.sh [MSG]          呼び出した場所のリポジトリを add/commit/push
#   bash scripts/github.sh clone URL [先] URL を clone (先は省略でカレントに作る)
#
#   URL に https://github.com/<org>/<repo>.git を渡すと、キーチェーンの
#   資格情報からユーザー名を探して https://<user>@github.com/... に
#   埋め込む (アカウントを URL で固定する。未登録なら聞かれる)。
#
set -euo pipefail

# キーチェーンに github.com の資格情報が無ければ、対話で聞いて保存する。
#   ユーザー名は URL に @user があればそれを使い、無ければ聞く。
#   トークンは画面に出さず (read -s) 保存後に検証する。
ensure_credential() {
    local url=$1 user
    user=$(printf '%s' "$url" | sed -n 's#https://\([^/@]*\)@.*#\1#p')
    # 既にあるなら何もしない (ユーザー名まで一致するものを探す)
    local q="protocol=https\nhost=github.com\n"
    [ -n "$user" ] && q+="username=$user\n"
    if printf "$q\n" | git credential fill 2>/dev/null | grep -q '^password='; then
        return 0
    fi
    [ -n "$user" ] || read -rp "GitHub ユーザー名: " user
    read -rsp "PAT (ghp_...): " token; echo
    [ -n "$token" ] || { echo "トークンが空です" >&2; exit 1; }
    printf 'protocol=https\nhost=github.com\nusername=%s\npassword=%s\n\n' \
        "$user" "$token" | git credential approve
    unset token
    echo "==> キーチェーンに保存しました (user=$user)"
}

cmd=${1:-提出}

if [ "$cmd" = clone ]; then
    [ $# -ge 2 ] || { echo "使い方: github.sh clone <URL> [先]" >&2; exit 1; }
    url=$2 dir=${3:-}
    ensure_credential "$url"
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
ensure_credential "$(git remote get-url origin 2>/dev/null || echo '')"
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
