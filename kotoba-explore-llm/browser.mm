// browser.mm — 自前のブラウザ取得部品 (Safari / WebKit は使わない)
// Foundation の NSURLSession を C++ から直接叩く。アプリを開かず、
// 「ブラウザで直接開いたのと同じ設定」の HTTP クライアントをここに持つ:
//   - 同じ UA / Accept / Accept-Language
//   - リダイレクトを追い、最終到達先と回数を返す (redirects.tsv の材料)
//   - 圧縮は URLSession が受けて自動で解く
//   - 読む量は 1 ページ 150KB まで、タイムアウト 12 秒 (webfetch と同じ)
// 呼び口は C の関数 1 つ。webfetch.cpp から curl の代わりに使う。
#import <Foundation/Foundation.h>
#import <cstdlib>
#import <cstring>
#import <string>

// リダイレクトを数えるだけの delegate (本体は completionHandler で受ける)
@interface NBRedirectCounter : NSObject <NSURLSessionDataDelegate>
@property int* nredir;
@property NSString** effective;
@end
@implementation NBRedirectCounter
- (void)URLSession:(NSURLSession*)s task:(NSURLSessionTask*)t
    willPerformHTTPRedirection:(NSHTTPURLResponse*)resp
    newRequest:(NSURLRequest*)req
    completionHandler:(void (^)(NSURLRequest*))h {
    (*self.nredir)++;
    if(self.effective) *self.effective = resp.URL.absoluteString;
    h(req);
}
@end

// 本体。cookie が非 NULL なら Cookie ヘッダを付ける (ログイン済みクロール)。
// webfetch は cookie.tsv (<host>\t<cookie>) から読んだ値を渡す。データで足す
// ので、取得経路は 1 本のまま (nb_fetch / nb_fetch_cookie の 2 面は作らない)。
static char* nb_fetch_inner(const char* url_c, const char* cookie,
                            char* effective, size_t effsz,
                            int* nredir, size_t* outlen){
    @autoreleasepool {
        NSString* url = [NSString stringWithUTF8String:url_c];
        if(!url) return nullptr;
        NSMutableURLRequest* req = [NSMutableURLRequest
            requestWithURL:[NSURL URLWithString:url]
            cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
            timeoutInterval:12.0];
        [req setValue:@"Mozilla/5.0 (Macintosh) Chrome/124"
    forHTTPHeaderField:@"User-Agent"];
        [req setValue:@"text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8"
    forHTTPHeaderField:@"Accept"];
        [req setValue:@"ja,en-US;q=0.8,en;q=0.7"
    forHTTPHeaderField:@"Accept-Language"];
        if(cookie && cookie[0])
            [req setValue:[NSString stringWithUTF8String:cookie]
        forHTTPHeaderField:@"Cookie"];

        NSString* eff = url;
        int nr = 0;
        NBRedirectCounter* dlg = [NBRedirectCounter new];
        dlg.nredir = &nr; dlg.effective = &eff;
        NSURLSession* sess = [NSURLSession
            sessionWithConfiguration:
                [NSURLSessionConfiguration defaultSessionConfiguration]
            delegate:dlg delegateQueue:nil];

        dispatch_semaphore_t sem = dispatch_semaphore_create(0);
        __block NSMutableData* data = [NSMutableData data];
        NSURLSessionDataTask* task = [sess dataTaskWithRequest:req
            completionHandler:^(NSData* d, NSURLResponse* r, NSError* e){
                (void)r;
                if(d && !e && d.length < 150000) [data appendData:d];
                else if(d && !e){                     // 150KB で打ち切り
                    [data appendData:
                        [d subdataWithRange:NSMakeRange(0,150000)]];
                }
                dispatch_semaphore_signal(sem);
            }];
        [task resume];
        dispatch_semaphore_wait(sem,
            dispatch_time(DISPATCH_TIME_NOW, 15LL*NSEC_PER_SEC));
        [sess finishTasksAndInvalidate];

        if(effective){
            strncpy(effective, eff.UTF8String?eff.UTF8String:url_c, effsz-1);
            effective[effsz-1]=0;
        }
        if(nredir) *nredir = nr;
        if(data.length==0) return nullptr;
        if(outlen) *outlen = data.length;
        char* out = (char*)malloc(data.length+1);
        memcpy(out, data.bytes, data.length);
        out[data.length]=0;
        return out;
    }
}

extern "C" char* nb_fetch(const char* url_c,
                          char* effective, size_t effsz,
                          int* nredir, size_t* outlen){
    return nb_fetch_inner(url_c, nullptr, effective, effsz, nredir, outlen);
}

extern "C" char* nb_fetch_cookie(const char* url_c, const char* cookie,
                                 char* effective, size_t effsz,
                                 int* nredir, size_t* outlen){
    return nb_fetch_inner(url_c, cookie, effective, effsz, nredir, outlen);
}
