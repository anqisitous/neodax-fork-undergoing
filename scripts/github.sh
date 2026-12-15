#!/usr/bin/env bash
#
# github.sh - 1 本で clone も commit/push もやる
#
# github.sh を自身でcommit & push する
#
#   bash scripts/github.sh [MSG]            呼び出し場所のリポジトリを add/commit/push
#     - 引数なしはメッセージ「提出」。メッセージを書くときは第 1 引数に置く
#       例: bash scripts/github.sh
#           bash scripts/github.sh "修正"
#   bash scripts/github.sh URL [名前]        URL を clone (名前=アカウント名)
#     - 引数の個数で場合分けする: 0〜1 個は commit/push、2〜3 個は clone
#
#   clone は第 3 引数のアカウント名を使う:
#     - URL を https://<名前>@github.com/... にして push/pull の認証を固定
#     - キーチェーンにその名前の資格情報が無ければ PAT を確認入力して保存
#     - clone 後、そのリポジトリのコミット作者 (user.name/user.email) を
#       その名前に設定する (email は <名前>@users.noreply.github.com)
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

msg=${1:-提出}

if [ $# -ge 2 ]; then
    # 2〜3 個は clone モード (URL [名前])
    [ $# -le 3 ] || { echo "使い方: github.sh [MSG] / github.sh URL [名前]" >&2; exit 1; }
    url=$1 name=${2:-}
    # 第 3 引数のアカウント名で認証を固定する (URL に埋め込む)。
    # 省略時は URL から決め打ちしない (オーナー≠自分の共同編集リポジトリでは
    # 自分のアカウントが必要なので、キーチェーンの既定資格情報に任せる)
    case $url in
        https://github.com/*)
            [ -n "$name" ] && url="https://$name@${url#https://}" ;;
    esac
    ensure_credential "$url"
    echo "==> git clone $url"
    if [ -n "$name" ]; then
        dir=${url##*/}
        git clone "$url" "${dir%.git}"
        # clone したリポジトリのコミット作者をそのアカウントにする
        git -C "${dir%.git}" config user.name "$name"
        git -C "${dir%.git}" config user.email "$name@users.noreply.github.com"
        echo "==> コミット作者を $name に設定しました"
    else
        git clone "$url"
    fi
    echo "==> 完了"
    exit 0
fi

# ---- commit / push (呼び出した場所のリポジトリを対象にする) ----
git rev-parse --show-toplevel >/dev/null || { echo "git リポジトリの外です" >&2; exit 1; }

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
