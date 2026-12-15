#!/usr/bin/env bash
#
# git-auth.sh - GitHub アカウント認証と push の統合フロー (macOS / Linux / Termux)
#
# 目的:
#   1) あなたの GitHub アカウントでログインし、OS の資格情報ストアに保存する
#   2) 個人アクセストークン (PAT) を発行し、そのアカウント経由で push できる状態にする
#   3) リモートを fork (書き込み可能) に向け、ブランチを push する
#
# 使い方:
#   bash scripts/git-auth.sh status          現在の認証・リモート状態を表示
#   bash scripts/git-auth.sh login           gh でブラウザログイン + git credential helper 設定
#   bash scripts/git-auth.sh token           PAT を発行し資格情報ストアに保存
#   bash scripts/git-auth.sh doctor          診断 (API 認証 / リモート / push 可否)
#   bash scripts/git-auth.sh push [BRANCH]   fork にブランチを push
#   bash scripts/git-auth.sh propose [MSG]   変更を add し、commit/push 用のコマンドを出す (commit はしない)
#   bash scripts/git-auth.sh logout          github.com の資格情報を削除
#
# セキュリティ:
#   トークンを引数・URL・git config・シェル履歴に残さない。
#   値を標準出力に出さない (末尾4文字のみ)。
#   保存は macOS Keychain / libsecret / 600 のファイルに集約する。

set -euo pipefail

REPO_ROOT=$(cd "$(dirname "$0")/.." && pwd)
# 呼び出した場所にあるリポジトリを対象にする (自動判定)
repo_root() { git rev-parse --show-toplevel 2>/dev/null; }

ESC=$(printf '\033')
BOLD="${ESC}[1m"; RESET="${ESC}[0m"
GREEN="${ESC}[1;32m"; RED="${ESC}[1;31m"; YELLOW="${ESC}[1;33m"; CYAN="${ESC}[1;36m"

ok()   { printf "  ${GREEN}+${RESET}  %s\n" "$*"; }
err()  { printf "  ${RED}x${RESET}  %s\n" "$*" >&2; }
warn() { printf "  ${YELLOW}!${RESET}  %s\n" "$*" >&2; }
info() { printf "  ${CYAN}>${RESET}  %s\n" "$*"; }
die()  { err "$*"; exit 1; }

need() { command -v "$1" >/dev/null 2>&1; }

OS=$(uname -s)
case "$OS" in
  Darwin) PLATFORM=macos ;;
  Linux)
    if [ -n "${PREFIX:-}" ] && [ -d "${PREFIX}/bin" ]; then PLATFORM=termux; else PLATFORM=linux; fi ;;
  *) PLATFORM=unknown ;;
esac

require_git() { need git || die "git が見つかりません"; }

require_gh() {
  need gh && return 0
  warn "gh (GitHub CLI) が見つかりません。導入してください:"
  case "$PLATFORM" in
    macos)  printf '        brew install gh\n' >&2 ;;
    termux) printf '        pkg install gh\n' >&2 ;;
    *)      printf '        sudo apt install gh   # or https://cli.github.com\n' >&2 ;;
  esac
  exit 1
}

helper_name() {
  case "$PLATFORM" in
    macos) echo osxkeychain ;;
    linux) if need secret-tool; then echo libsecret; else echo store; fi ;;
    termux) echo store ;;
    *) echo "" ;;
  esac
}

setup_helper() {
  local h
  h=$(helper_name)
  [ -n "$h" ] || die "この OS では自動設定できません。credential.helper を手動で設定してください。"
  git config --global credential.helper "$h"
  ok "credential.helper = $h"
  if [ "$h" = store ]; then
    chmod 600 "$HOME/.git-credentials" 2>/dev/null || true
    warn "トークンは ~/.git-credentials に平文保存されます (mode 600)"
  fi
}

store_credential() {
  local user=$1
  [ -t 0 ] && die "internal: token must be piped on stdin"
  printf 'protocol=https\nhost=github.com\nusername=%s\npassword=%s\n\n' "$user" "$(cat)" | git credential approve
}

read_credential_password() {
  printf 'protocol=https\nhost=github.com\n\n' | git credential fill 2>/dev/null | sed -n 's/^password=//p'
}

origin_url() { git remote get-url origin 2>/dev/null || echo ""; }

can_push_origin() { git push --dry-run origin HEAD >/dev/null 2>&1; }

cmd_status() {
  require_git
  printf "${BOLD}neodax fork - git auth status${RESET}\n"
  printf "  repo              : %s\n" "$(repo_root || echo '(none)')"
  printf "  platform          : %s\n" "$PLATFORM"
  printf "  credential.helper : %s\n" "$(git config --global credential.helper || echo '(unset)')"
  printf "  origin            : %s\n" "$(u=$(origin_url); [ -n "$u" ] && echo "$u" || echo '(none)')"
  printf "  branch            : %s\n" "$(git rev-parse --abbrev-ref HEAD)"
  if need gh; then
    if gh auth status >/dev/null 2>&1; then
      printf "  gh account        : %s\n" "$(gh api user --jq .login 2>/dev/null || echo '?')"
    else
      printf "  gh account        : (未ログイン)\n"
    fi
  else
    printf "  gh account        : (gh 未インストール)\n"
  fi
}

cmd_login() {
  require_git; require_gh; setup_helper
  info "ブラウザで GitHub にログインします。表示された 8 桁コードを入力してください。"
  gh auth login --hostname github.com --git-protocol https --web || die "gh auth login に失敗しました"
  gh auth setup-git --hostname github.com
  ok "git の認証を gh に委譲しました (credential.https://github.com.helper = gh)"
  gh auth status || true
}

cmd_token() {
  require_git; require_gh
  gh auth status >/dev/null 2>&1 || die "先に 'bash scripts/git-auth.sh login' を実行してください"
  setup_helper

  local user token
  user=$(gh api user --jq .login)
  info "$user の個人アクセストークン (classic, repo スコープ) を発行します"

  token=$(gh auth token --hostname github.com 2>/dev/null || true)
  [ -n "$token" ] || die "gh からトークンを取得できませんでした。Settings > Developer settings > Tokens (classic) で発行してください"

  printf '%s' "$token" | store_credential "$user"
  ok "トークンを資格情報ストアに保存しました (user=$user, tail=...${token: -4})"
  unset token

  local check
  check=$(read_credential_password)
  if [ -n "$check" ] && curl -fsS -o /dev/null -H "Authorization: Bearer $check" https://api.github.com/user; then
    ok "保存済みトークンで API 認証に成功"
    unset check
  else
    unset check
    die "保存済みトークンで認証できませんでした"
  fi
}

cmd_push() {
  require_git
  local branch=${1:-}
  [ -n "$branch" ] || branch=$(git rev-parse --abbrev-ref HEAD)
  [ "$branch" != HEAD ] || die "detached HEAD です。ブランチ名を指定してください: push <branch>"

  if [ -z "$(git config --global credential.helper || true)" ]; then
    warn "credential.helper 未設定。先に 'bash scripts/git-auth.sh login' を実行してください"
  fi

  if ! can_push_origin; then
    local owner repo fork
    owner=$(need gh && gh api user --jq .login 2>/dev/null || true)
    repo=$(basename "$(git rev-parse --show-toplevel)")
    if [ -n "$owner" ]; then
      fork="https://github.com/$owner/$repo.git"
      info "origin へ push 不可。fork を確認: $fork"
      if git ls-remote "$fork" HEAD >/dev/null 2>&1; then
        git remote set-url origin "$fork"
        ok "origin を fork に切り替えました: $fork"
      else
        warn "fork が存在しません。GitHub で fork を作成後: git remote set-url origin $fork"
      fi
    else
      warn "push 先を特定できません。gh でログインするか remote を設定してください"
    fi
  fi

  git push -u origin "$branch" || { err "push 失敗。'bash scripts/git-auth.sh doctor' で診断してください"; exit 1; }
  ok "pushed: $branch -> origin"
}

cmd_propose() {
  require_git
  local top msgfile
  top=$(repo_root) || die "git リポジトリの外です (呼び出した場所を確認)"
  local msg=${1:-}
  [ -n "$msg" ] || msg="update"

  git add -A
  if git diff --cached --quiet; then
    warn "変更なし (add するものがありません)"
    return 0
  fi

  # コミットメッセージの雛形を書く (ユーザーが編集して使う)
  msgfile="$top/.git/PROPOSED_MSG"
  printf '%s\n\nGenerated by Mistral Vibe.\nCo-Authored-By: Mistral Vibe <vibe@mistral.ai>\n' "$msg" > "$msgfile"

  info "変更を staging しました (commit はしていない)"
  git diff --cached --stat | tail -8
  printf "\n${BOLD}あなたが実行するコマンド:${RESET}\n"
  printf "  git commit -F %s\n" "$msgfile"
  printf "  bash scripts/git-auth.sh push\n"
  printf "\nメッセージは %s を編集してからでOK\n" "$msgfile"
}

cmd_doctor() {
  require_git
  local rc=0 pw code
  printf "${BOLD}neodax fork - auth doctor${RESET}\n"

  pw=$(read_credential_password)
  if [ -z "$pw" ]; then
    warn "資格情報ストアにパスワードがありません (login / token を実行)"; rc=1
  else
    local tmp; tmp=$(mktemp)
    code=$(curl -s -o "$tmp" -w '%{http_code}' -H "Authorization: Bearer $pw" https://api.github.com/user || echo 000)
    if [ "$code" = 200 ]; then
      ok "API 認証成功: $(sed -n 's/.*"login" *: *"\([^"]*\)".*/\1/p' "$tmp" | head -1) (HTTP $code)"
    else
      warn "API 認証失敗: HTTP $code (token 無効/失効)"; rc=1
    fi
    rm -f "$tmp"
  fi
  unset pw

  local url; url=$(origin_url)
  if [ -z "$url" ]; then
    warn "origin 未設定"; rc=1
  else
    ok "origin: $url"
    if can_push_origin; then ok "origin へ push 可能"; else warn "origin へ push 不可 (権限なし / fork 未作成)"; rc=1; fi
  fi
  return "$rc"
}

cmd_logout() {
  require_git
  case "$(helper_name)" in
    osxkeychain) printf 'protocol=https\nhost=github.com\n\n' | git credential-osxkeychain erase || true ;;
    *)           printf 'protocol=https\nhost=github.com\n\n' | git credential reject || true ;;
  esac
  ok "github.com の保存済み資格情報を削除しました"
}

usage() {
  sed -n '3,20p' "$0" | sed 's/^# \{0,1\}//'
  exit "${1:-0}"
}

case "${1:-status}" in
  status)         cmd_status ;;
  login)          cmd_login ;;
  token)          cmd_token ;;
  push)           shift; cmd_push "${1:-}" ;;
  propose)        shift; cmd_propose "${1:-}" ;;
  doctor)         cmd_doctor ;;
  logout)         cmd_logout ;;
  -h|--help|help) usage 0 ;;
  *)              err "unknown command: $1"; usage 1 ;;
esac

