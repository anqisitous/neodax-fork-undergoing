#!/bin/sh
# 短い名前のビルダ。ログは /tmp/b.log、成功時は何も出さない。
cd "$(dirname "$0")" || exit 1
exec bash gui/build.sh > /tmp/b.log 2>&1
