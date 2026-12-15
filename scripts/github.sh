#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

msg="${1:-提出}"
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
