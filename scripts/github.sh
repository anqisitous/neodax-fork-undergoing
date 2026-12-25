#!/usr/bin/env bash
#
# github.sh - 1 本で clone も commit/push もやる
#
# github.sh を自身でcommit & push する
#
#   bash scripts/github.sh [clone] [MSG] [FILE...]   add/commit/push
#     - 先頭が clone のとき:
#         clone URL [名前]              clone モード
#         clone MSG FILE...             MSG とパス指定で commit/push
#     - 先頭が clone 以外なら第 1 引数がメッセージ (省略時「提出」)、
#       残りはパス。第 1 引数がリポジトリ内のパスなら、全引数をパスとし
#       メッセージを「提出」にする (パス省略なら add -A)
#     例: bash scripts/github.sh                          全部 / 「提出」
#         bash scripts/github.sh "修正"                   全部 / メッセージ付き
#         bash scripts/github.sh 提出 a.sh b.sh           その 2 ファイルだけ
#         bash scripts/github.sh a.sh b.sh                その 2 ファイルだけ / 「提出」
#         bash scripts/github.sh clone 提出 a.sh b.sh     a.sh と b.sh だけ / メッセージ「提出」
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
    [ $# -ge 2 ] || { echo "使い方: github.sh clone <URL> [名前] / github.sh clone <MSG> FILE..." >&2; exit 1; }
    case "$2" in
      https://*|http://*|ssh://*|git://*|git@*)
        [ $# -le 3 ] || { echo "使い方: github.sh clone <URL> [名前]" >&2; exit 1; }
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
        ;;
      *)
        # URL でなければ第 2 引数をメッセージ、以降を対象パスにする。
        [ $# -ge 3 ] || { echo "使い方: github.sh clone <URL> [名前] / github.sh clone <MSG> FILE..." >&2; exit 1; }
        msg=$2
        shift 2
        ;;
    esac
else
    # 先頭引数がリポジトリ内のパスなら、メッセージ省略のパス指定として扱う。
    # それ以外は従来どおり第 1 引数をメッセージにする。
    if [ $# -gt 0 ] && {
        [ -e "$1" ] || git ls-files --error-unmatch -- "$1" >/dev/null 2>&1
    }; then
        msg=提出
    else
        msg=${1:-提出}
        if [ $# -gt 0 ]; then shift; fi
    fi
fi
paths=("$@")

# ---- commit / push (呼び出した場所のリポジトリを対象にする) ----
git rev-parse --show-toplevel >/dev/null || { echo "git リポジトリの外です" >&2; exit 1; }

ensure_credential "$(git remote get-url origin 2>/dev/null || echo '')"

echo "==> git add"
# 存在しない・追跡されていないパスは全体へフォールバックせず、エラーで止める。
# 空配列は bash 3.2 + set -u で展開エラーになるので個数で分ける
staged=()
if [ ${#paths[@]} -gt 0 ]; then
    for p in "${paths[@]}"; do
        if [ -e "$p" ] || git ls-files --error-unmatch -- "$p" >/dev/null 2>&1; then
            staged+=("$p")
        else
            echo "==> エラー: $p (存在しないか追跡されていません)" >&2
            exit 1
        fi
    done
fi
if [ ${#staged[@]} -gt 0 ]; then
    git add -- "${staged[@]}"
elif [ ${#paths[@]} -eq 0 ]; then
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
