#!/usr/bin/env bash
#
# github.sh - 1 本で clone も commit/push もやる
#
# github.sh を自身でcommit & push する
#
#   bash scripts/github.sh [clone] [MSG] [FILE...]   add/commit/push
#     - 先頭が clone のとき:
#         clone URL [名前]              clone モード (2 個以下続くとき)
#         clone FILE... (3 個以上)      メッセージ「提出」でそのパスだけ push
#     - 先頭が clone 以外なら第 1 引数がメッセージ (省略時「提出」)、
#       残りはパス (パス省略なら add -A)
#     例: bash scripts/github.sh                          全部 / 「提出」
#         bash scripts/github.sh "修正"                   全部 / メッセージ付き
#         bash scripts/github.sh 提出 a.sh b.sh           その 2 ファイルだけ
#         bash scripts/github.sh clone a.sh b.sh c.sh     その 3 ファイルだけ
#   bash scripts/github.sh clone URL [名前]  URL を clone (名前=アカウント名)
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

if [ "${1:-}" = clone ]; then
    # clone の後が 1 個 (URL 書き忘れ) は使い方を出して止める
    [ $# -ge 2 ] || { echo "使い方: github.sh clone <URL> [名前] / github.sh clone FILE... (3 個以上)" >&2; exit 1; }
    # clone の後が 2 個以下なら clone モード (URL [名前])、3 個以上はパス指定
    if [ $# -le 3 ]; then
        url=$2 name=${3:-}
        # 名前があれば URL に埋め込んで認証を固定する。なければキーチェーンの
        # 既定資格情報に任せる
        case $url in
            https://github.com/*)
                [ -n "$name" ] && url="https://$name@${url#https://}" ;;
        esac
        ensure_credential "$url"
        echo "==> git clone $url"
        dir=${url##*/}
        git clone "$url" "${dir%.git}"
        if [ -n "$name" ]; then
            # clone したリポジトリのコミット作者をそのアカウントにする
            git -C "${dir%.git}" config user.name "$name"
            git -C "${dir%.git}" config user.email "$name@users.noreply.github.com"
            echo "==> コミット作者を $name に設定しました"
        fi
        echo "==> 完了"
        exit 0
    fi
    # パス指定 push: メッセージ「提出」で第 2 引数以降をパスにする
    msg=提出
    shift
else
    msg=${1:-提出}
    if [ $# -gt 0 ]; then shift; fi
fi
paths=("$@")

# ---- commit / push (呼び出した場所のリポジトリを対象にする) ----
git rev-parse --show-toplevel >/dev/null || { echo "git リポジトリの外です" >&2; exit 1; }

ensure_credential "$(git remote get-url origin 2>/dev/null || echo '')"

echo "==> git add"
# 存在しない・追跡されていないパスは飛ばす (git add で止まらないように)。
# 空配列は bash 3.2 + set -u で展開エラーになるので個数で分ける
staged=()
for p in ${paths[@]+"${paths[@]}"}; do
    if [ -e "$p" ] || git ls-files --error-unmatch -- "$p" >/dev/null 2>&1; then
        staged+=("$p")
    else
        echo "==> スキップ: $p (存在しないか追跡されていません)"
    fi
done
if [ ${#staged[@]} -gt 0 ]; then
    git add -- "${staged[@]}"
else
    git add -A
fi

if git diff --cached --quiet; then
    echo "==> ステージされた変更なし: commit / push を省略します"
    exit 0
fi

echo "==> git commit -m \"$msg\""
git commit -m "$msg"

echo "==> git push origin HEAD"
git push origin HEAD

echo "==> 完了: $(git log --oneline -1)"
