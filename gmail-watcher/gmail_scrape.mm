// gmail_scrape.mm — Safari 上の Gmail タブを AppleScript (do JavaScript) で観測する層。
// Gmail API も IMAP も使わない。ユーザーがブラウザでログイン済みのセッションをそのまま利用するため
// 認証情報を一切扱わない・保存しない。
#import <Foundation/Foundation.h>

#include <array>
#include <string>
#include <vector>

// フィールド区切り / 行区切り。JS 側では String.fromCharCode(...) で作る
// (AppleScript 文字列リテラルへのバックスラッシュ埋め込みを避けるため)。
static const char kFieldSep = 1;
static const char kLineSep  = 10;

// Safari のどこかのウィンドウにある mail.google.com タブを返す AppleScript 逐語。
// 無ければ新規タブで Gmail を開いて待つ。
static const char *kSafariPrelude =
    "tell application \"Safari\"\n"
    "  set found to missing value\n"
    "  repeat with w in windows\n"
    "    try\n"
    "      repeat with t in tabs of w\n"
    "        if URL of t contains \"mail.google.com\" then\n"
    "          set found to t\n"
    "          exit repeat\n"
    "        end if\n"
    "      end repeat\n"
    "    end try\n"
    "    if found is not missing value then exit repeat\n"
    "  end repeat\n"
    "  if found is missing value then\n"
    "    if (count of windows) = 0 then\n"
    "      make new document with properties {URL:\"https://mail.google.com/\"}\n"
    "    else\n"
    "      tell front window to make new tab with properties {URL:\"https://mail.google.com/\"}\n"
    "    end if\n"
    "    set found to current tab of front window\n"
    "    delay 8\n"
    "  end if\n";

static const char *kSafariPostlude =
    "end tell\n";

// 未読一覧 (tr.zA.zE) を走査し、差出人・件名・先頭行を FS 区切りで返す JS。
// テキストの正規化は C++ 側で行う (JS にバックスラッシュを持ち込まない)。
static std::string jsScrape() {
    return
    "(function(){"
    "var FS=String.fromCharCode(1),RS=String.fromCharCode(10),out=[];"
    "var rows=document.querySelectorAll('tr.zA.zE');"
    "var n=rows.length;if(n>50)n=50;"
    "for(var i=0;i<n;i++){"
    "var r=rows[i];"
    "var f=r.querySelector('.yW .yP,.yW .zF');"
    "var s=r.querySelector('.bog');"
    "var b=r.querySelector('.y2');"
    "out.push((f?f.textContent:'')+FS+(s?s.textContent:'')+FS+(b?b.textContent:''));"
    "}"
    "return out.join(RS);"
    "})()";
}

// index i 番目の未読行のチェックボックスをクリックし、ツールバーの削除ボタン
// (act=10 / aria-label に 削除/Delete を含む) を押す JS。Gmail 画面経由なので
// 実際に Gmail 上で Trash へ移動する。
static std::string jsDelete(int i) {
    return
    "(function(){"
    "var rows=document.querySelectorAll('tr.zA.zE');"
    "if(rows.length<=" + std::to_string(i) + ")return 'ERR:row gone';"
    "var r=rows[" + std::to_string(i) + "];"
    "var cb=r.querySelector('div[role=checkbox]');"
    "if(cb)cb.click();"
    "var del=document.querySelector('div[gh=\"tm\"] div[act=\"10\"]');"
    "if(!del){"
    "var bs=document.querySelectorAll('div[gh=\"tm\"] [role=button],div[gh=\"tm\"] div[act]');"
    "for(var j=0;j<bs.length;j++){"
    "var a=(bs[j].getAttribute('aria-label')||'')+' '+(bs[j].getAttribute('data-tooltip')||'');"
    "if(a.indexOf(String.fromCharCode(21066, 38500))>=0||a.indexOf('Delete')>=0||a.indexOf('delete')>=0){del=bs[j];break;}"
    "}"
    "}"
    "if(!del)return 'ERR:no delete button';"
    "del.click();"
    "return 'DELETED';"
    "})()";
}

// AppleScript 全体に組み立てる (JS は二重引用符を含むので AppleScript 側の
// エスケープ \" に置換する)。
static std::string wrapScript(const std::string &js) {
    std::string esc;
    for (char c : js) {
        if (c == '"') esc += "\\\"";
        else if (c == '\\') esc += "\\\\";
        else esc += c;
    }
    std::string s = kSafariPrelude;
    s += "  set js to \"" + esc + "\"\n";
    s += "  set res to do JavaScript js in found\n";
    s += kSafariPostlude;
    s += "return res\n";
    return s;
}

// osascript を stdin 経由で実行し stdout を返す。
static std::string runOsascript(const std::string &script, int *rc, std::string *err) {
    @autoreleasepool {
        NSTask *task = [[NSTask alloc] init];
        task.launchPath = @"/usr/bin/osascript";
        task.arguments = @[];
        NSPipe *in = [NSPipe pipe];
        NSPipe *out = [NSPipe pipe];
        NSPipe *errPipe = [NSPipe pipe];
        task.standardInput = in;
        task.standardOutput = out;
        task.standardError = errPipe;
        @try {
            [task launch];
        } @catch (NSException *e) {
            if (err) *err = "osascript 起動失敗";
            if (rc) *rc = -1;
            return "";
        }
        NSData *data = [@(script.c_str())
            dataUsingEncoding:NSUTF8StringEncoding];
        [in.fileHandleForWriting writeData:data];
        [in.fileHandleForWriting closeFile];
        NSData *o = [out.fileHandleForReading readDataToEndOfFile];
        NSData *e = [errPipe.fileHandleForReading readDataToEndOfFile];
        [task waitUntilExit];
        if (rc) *rc = task.terminationStatus;
        if (err) *err = [[[NSString alloc] initWithData:e encoding:NSUTF8StringEncoding] UTF8String] ?: "";
        NSString *os = [[NSString alloc] initWithData:o encoding:NSUTF8StringEncoding];
        return os ? std::string(os.UTF8String) : "";
    }
}

// テキスト内の改行・タブ・区切り文字を空白へ (行パースを壊さないため)。
static void sanitize(std::string &s) {
    for (char &c : s)
        if (c == '\n' || c == '\r' || c == '\t' || c == kFieldSep) c = ' ';
}

// 未読一覧を取得する。失敗時は ok=false。
std::vector<std::array<std::string,3>> gmailFetchUnread(bool *ok, std::string *err) {
    *ok = false;
    std::vector<std::array<std::string,3>> rows;
    int rc = 0; std::string e;
    std::string out = runOsascript(wrapScript(jsScrape()), &rc, &e);
    if (rc != 0) {
        if (err) *err = "osascript 失敗: " + e + " (Safari の「開発 > Apple Events からの JavaScript を許可」を確認)";
        return rows;
    }
    size_t start = 0;
    while (start < out.size()) {
        size_t nl = out.find(kLineSep, start);
        std::string line = out.substr(start, (nl == std::string::npos ? out.size() : nl) - start);
        start = (nl == std::string::npos) ? out.size() : nl + 1;
        if (line.empty()) continue;
        std::array<std::string,3> f;
        size_t p = 0;
        for (int i = 0; i < 3; i++) {
            size_t fs = line.find(kFieldSep, p);
            f[i] = line.substr(p, (fs == std::string::npos ? line.size() : fs) - p);
            p = (fs == std::string::npos) ? line.size() : fs + 1;
        }
        for (auto &v : f) sanitize(v);
        rows.push_back(f);
    }
    *ok = true;
    return rows;
}

// i 番目の未読を Gmail 上で削除 (Trash へ移動)。 成功時 ok=true。
void gmailDeleteUnread(int index, bool *ok, std::string *msg) {
    *ok = false;
    int rc = 0; std::string e;
    std::string out = runOsascript(wrapScript(jsDelete(index)), &rc, &e);
    std::string trimmed;
    for (char c : out) if (c != '\n' && c != '\r') trimmed += c;
    if (rc != 0) { if (msg) *msg = "osascript 失敗: " + e; return; }
    if (trimmed.find("DELETED") != std::string::npos) {
        *ok = true;
        if (msg) *msg = "Gmail で Trash へ移動しました";
    } else {
        if (msg) *msg = "削除失敗: " + trimmed;
    }
}
