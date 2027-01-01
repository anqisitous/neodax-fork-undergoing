# 動画サイト調査メモ

URLメモの置き場 (`../queries.rest`、現在は未作成) の隣に置く、動画サイトごとの調査ノートです。
Cookie値、署名付きメディアURL、個人情報はこのフォルダに保存しない。

## YouTube (watch page)

確認したURL: `https://www.youtube.com/watch?v=jNQXAC9IVRw`
ブラウザ: `/Applications/Brave Browser.app` (Cookieは `youtube.com` のみ一時利用)

### 動画に関連する具体な通信

- WKWebViewの検査JSONの `requests` に、拡張子のない
  `*.googlevideo.com/videoplayback?...` が記録される。
- 同じJSONには `www.youtube.com/youtubei/v1/player` も記録される。
  これはメディア本体ではなく、ストリーム情報を返すAPIとして扱う。
- `video` 要素の `src` は `blob:` になる場合がある。実際の取得先は
  `requests` の `googlevideo.com/videoplayback` を優先する。
- `src/integration/web/nx_web.cpp` は、この `/videoplayback` を
  `Segment`、player APIを `Resource` として分類するようにした。

### 見るべきJS・応答

- playerの `base.js` / `network.js` / `remote.js`
- `youtubei/v1/player` の応答に含まれるストリーム情報
- `googlevideo.com/videoplayback` の応答ヘッダーとSABR関連の要求

現在の直接取得は HTTP 200 でも `application/vnd.yt-ump` の
`sabr.malformed_config` (31バイト) で、動画データとは認定していない。
次の調査は、player APIの応答とSABR要求のヘッダーを比較すること。

## 検索タブ・header左端のホーム相当UI

静的HTMLの先頭だけではこれらの属性を確認できなかったため、
次のlive DOM検査で認識する。

- 検索: `input[name="search_query"]`, `#search`, `ytd-searchbox`,
  `yt-searchbox`, 検索を表す `aria-label` を持つ tab/button
- header: `ytd-masthead`, `#masthead-container`, `ytd-topbar-logo-renderer`
- ホーム相当: header内の `a#logo`、ホーム/YouTubeを表す
  `aria-label` のある interactive element、header内で最初に来る
  link/button

認識結果は、要素の tag/id/class/role/aria-label/text と、
header内での位置をメモに残す。Cookieやページ本文は残さない。
