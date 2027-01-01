# 動画読み込み要求プロンプト

次の要求を neodax で実行せよ。

## 目的

ユーザーが指定したブラウザ app path の Cookie を使い、YouTube などの動画サイトから動画を実際に読み、動画に関連する通信とUIを特定する。現在の許可済み app path は `/Applications/Brave Browser.app`。Cookie値、署名付きメディアURL、個人情報をログやメモに残さない。

## 必須の手順

1. Cookieは、指定されたブラウザ app path から必要なホストだけを読み、値を出力しない。isolated な偽pathや、ユーザー指定外のブラウザで代用しない。
2. 実装は neodax のネイティブC++経路を使う。Pythonや `.sh` は使わず、実行時間と突っかかり点は `tools/process_observe` で計測する。
3. 現在位置のセグメントだけを少量読む。一度に大量要求をしない。未実行の低優先依頼は先に取消し、実行中の依頼は開始が早い＝長く実行しているものから取消す。失敗時は候補を順に fallback する。
4. 動画本体は `googlevideo.com/videoplayback`、HLS/MPD など実際のメディア応答を優先する。watchページ本体や `blob:` を動画と誤認しない。`youtubei/v1/player` はストリーム情報APIとして扱う。
5. playerの `base.js` / `network.js` / `remote.js`、player API応答、メディア応答ヘッダーとSABR関連の要求を検査する。通信前に候補を選び、必要なら順に試す。
6. live DOMで検索タブと header左端のホーム相当要素を認識する。tag/id/class/role/aria-label/textと header内での位置を記録する。静的HTMLだけでは判定しない。
7. 動画サイトの調査メモは `kotoba-explore-llm/queries.rest` の隣の `video-site-notes/` に置く。Cookieや署名付きURLは保存しない。

## 現在の未解決点

BraveのCookieで `googlevideo.com/videoplayback` を選択できるが、直接取得は31バイトの `sabr.malformed_config` で、動画データではない。watchページHTMLも動画ではない。player API応答とSABR要求ヘッダーを比較して原因を特定する。

## 完了条件

- HTMLやエラー応答ではなく、メディアとして内容とContent-Typeを確認できる動画データを取得する。
- 検索タブと header左端のホーム相当UIを特定する。
- 実行時間、候補、失敗原因、UI認識結果を `video-site-notes/` に残す。
