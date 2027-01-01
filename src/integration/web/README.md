# Web / video scrape

PDF の `nx_view` とは分けて、通信計画だけを持つ分類です。

- `nx_web.*`: URL、Cookie、Request の状態、先読みした候補からの計画、取消スケジューラ
- `nx_video.*`: HLS のメディア・シーケンス、現在のセグメント、Range の先頭読み
- `nx_web_mac.mm`: WKWebView の JS 検査と NSURLSession の実際の通信
- `nx_browser_cookie.mm`: ブラウザ app / Cookies DB と Keychain を native で読む
- `nx_web_command.cpp`: `video` / `web-scrape` / `browser-cookie` の共通入口

## 読む位置と取消

現在の位置を含むセグメントを最優先にし、デフォルトはそのセグメントの先頭
16 KiB だけを Range 要求します。前のセグメントをまとめて読みません。
サーバが Range を無視しても `max_bytes` で応答を打ち切ります。

未実行の低優先度依頼は先に取り消します。実行中の依頼は優先度ではなく、
`started_at` が古いもの、つまり **早く開始して長く実行しているものから**
取消フラグを立てます。現在のセグメントが取れないときは、取消した候補を
順番に戻して fallback します。

## spec から C++ へ

`video_scrape_the2.jp` は neodax の `vibe --workflow the2` に渡せる workflow spec です。

```sh
./bin/neodax-ui vibe --spec src/integration/web/video_scrape_the2.jp \
  --workflow the2 --out /tmp/video_scrape_the2.cpp
```

`video_range` は neodax の組み込み spec にも登録済みです。

```sh
./bin/neodax-ui gen --spec video_range --class NxVideoRange \
  --out src/integration/web/nx_video_range_generated.hpp
```

生成した `NxVideoRange` を `nx_video.cpp` が使い、spec と実行計画の range を
同じ表現で結びます。PDF 用の view は変更していません。

## コマンド

```sh
./bin/neodax-ui browser-cookie --browser-path '/Applications/Brave Browser.app'
./bin/neodax-ui video --url 'https://example.test/index.m3u8' --offset 1050 --bytes 16384
./bin/neodax-ui video --url 'https://example.test/watch' --plan
./bin/neodax-ui web-scrape --url 'https://example.test/' --plan
```

`--plan` は通信候補を先に表示し、セグメント要求を実行しません。
Cookie の値は標準出力やログに出しません。`cookie.tsv` は既存の hex 列形式です。

## 回帰テスト

```sh
cc -std=c99 -Isrc -Isrc/integration -c src/integration/nx_json.c -o /tmp/nx_json_test.o
c++ -std=c++17 -Isrc -Isrc/integration \
  src/integration/web/tests/nx_web_test.cpp \
  src/integration/web/nx_web.cpp src/integration/web/nx_video.cpp \
  /tmp/nx_json_test.o -pthread -o /tmp/nx_web_test
/tmp/nx_web_test
```
