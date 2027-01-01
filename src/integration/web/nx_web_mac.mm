#if defined(__APPLE__)

#import <AppKit/AppKit.h>
#import <WebKit/WebKit.h>

#include "nx_web.hpp"
#include "../nx_json.h"

#include <algorithm>
#include <cstring>

// Objective-C の宣言は C++ namespace の内側に置けないため、
// loader と helper は global scope に置く。公開 API だけ nxweb に入れる。
static NSString *nx_string(const std::string &s) {
    return [NSString stringWithUTF8String:s.c_str()] ?: @"";
}

@interface NXDataLoader : NSObject <NSURLSessionDataDelegate> {
@public
    dispatch_semaphore_t _semaphore;
    std::shared_ptr<std::atomic<bool>> _cancelled;
    size_t _maxBytes;
    BOOL _finished;
}
@property(nonatomic) NSInteger status;
@property(nonatomic, copy) NSString *effectiveURL;
@property(nonatomic, copy) NSString *contentType;
@property(nonatomic, copy) NSString *errorText;
@property(nonatomic, strong) NSMutableData *data;
@property(nonatomic) BOOL truncated;
- (instancetype)initWithCancel:(std::shared_ptr<std::atomic<bool>>)cancelled
                      maxBytes:(size_t)maxBytes;
- (void)finish;
@end

@implementation NXDataLoader
- (instancetype)initWithCancel:(std::shared_ptr<std::atomic<bool>>)cancelled
                      maxBytes:(size_t)maxBytes {
    self = [super init];
    if (self) {
        _semaphore = dispatch_semaphore_create(0);
        _cancelled = cancelled;
        _maxBytes = maxBytes ? maxBytes : 256 * 1024;
        _data = [NSMutableData data];
        _status = 0;
        _finished = NO;
        _truncated = NO;
    }
    return self;
}
- (void)finish {
    if (_finished) return;
    _finished = YES;
    dispatch_semaphore_signal(_semaphore);
}
- (void)URLSession:(NSURLSession *)session
              dataTask:(NSURLSessionDataTask *)dataTask
didReceiveResponse:(NSURLResponse *)response
 completionHandler:(void (^)(NSURLSessionResponseDisposition))completionHandler {
    (void)session;
    self.status = [(NSHTTPURLResponse *)response statusCode];
    self.effectiveURL = response.URL.absoluteString;
    self.contentType = response.MIMEType ?: @"";
    completionHandler(NSURLSessionResponseAllow);
}
- (void)URLSession:(NSURLSession *)session
              dataTask:(NSURLSessionDataTask *)dataTask
        didReceiveData:(NSData *)data {
    (void)session;
    if (_cancelled->load()) {
        [dataTask cancel];
        [self finish];
        return;
    }
    const size_t have = self.data.length;
    if (have < _maxBytes) {
        const size_t room = _maxBytes - have;
        const size_t take = std::min(room, data.length);
        if (take) [self.data appendBytes:data.bytes length:take];
        if (take < data.length || self.data.length >= _maxBytes) self.truncated = YES;
    }
    if (self.data.length >= _maxBytes) {
        self.truncated = YES;
        [dataTask cancel];
    }
}
- (void)URLSession:(NSURLSession *)session
              task:(NSURLSessionTask *)task
didCompleteWithError:(NSError *)error {
    (void)session;
    (void)task;
    if (error && !_cancelled->load()) self.errorText = error.localizedDescription;
    [self finish];
}
@end

@interface NXInspectLoader : NSObject <WKNavigationDelegate>
@property(nonatomic) BOOL finished;
@property(nonatomic, copy) NSString *effective;
@property(nonatomic, copy) NSString *json;
@property(nonatomic, copy) NSString *html;
@property(nonatomic, copy) NSString *errorText;
- (void)readResult:(WKWebView *)webView;
@end

@implementation NXInspectLoader
- (void)webView:(WKWebView *)webView
didFinishNavigation:(WKNavigation *)navigation {
    (void)navigation;
    self.effective = webView.URL.absoluteString;
    // ページの非同期通信が記録されるまでの短い猶予。ここは通信計画の
    // 材料を読むだけで、動画セグメント自体は別の Request として計画する。
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.75 * NSEC_PER_SEC)),
                   dispatch_get_main_queue(), ^{ [self readResult:webView]; });
}
- (void)webView:(WKWebView *)webView didFailNavigation:(WKNavigation *)navigation
      withError:(NSError *)error {
    (void)webView; (void)navigation;
    self.errorText = error.localizedDescription;
    self.finished = YES;
}
- (void)webView:(WKWebView *)webView
didFailProvisionalNavigation:(WKNavigation *)navigation
      withError:(NSError *)error {
    (void)webView; (void)navigation;
    self.errorText = error.localizedDescription;
    self.finished = YES;
}
- (void)readResult:(WKWebView *)webView {
    if (self.finished) return;
    self.effective = webView.URL.absoluteString;
    NSString *script =
        @"(()=>{"
         "const abs=u=>{try{return new URL(u,location.href).href}catch(e){return ''}};"
         "const videos=[];"
         "document.querySelectorAll('video').forEach(v=>videos.push({src:abs(v.currentSrc||v.src||''),currentTime:Number(v.currentTime)||0}));"
         "document.querySelectorAll('source').forEach(v=>{const u=abs(v.src||'');if(u)videos.push({src:u,currentTime:0})});"
         "const resources=performance.getEntriesByType('resource').map(e=>({url:e.name,initiator:e.initiatorType||''}));"
         "const scripts=[...document.scripts].map(s=>abs(s.src||'')).filter(Boolean);"
         "const requests=(window.__neodaxRequests||[]).map(r=>({url:r.url,initiator:r.initiator||''}));"
         "const html=(document.documentElement?document.documentElement.outerHTML:'').slice(0,524288);"
         "return JSON.stringify({url:location.href,videos:videos,resources:resources,scripts:scripts,requests:requests,html:html});"
         "})()";
    [webView evaluateJavaScript:script completionHandler:^(id value, NSError *error) {
        if (error) self.errorText = error.localizedDescription;
        else if ([value isKindOfClass:[NSString class]]) self.json = value;
        self.finished = YES;
    }];
}
@end

static NSString *nx_instrumentation_script() {
    return @"(()=>{"
             "if(window.__neodaxRequests)return;window.__neodaxRequests=[];"
             "const rec=(u,i)=>{try{const x=new URL(u,location.href).href;window.__neodaxRequests.push({url:x,initiator:i||''});if(window.__neodaxRequests.length>256)window.__neodaxRequests.shift()}catch(e){}};"
             "if(window.fetch){const old=window.fetch;window.fetch=function(input,init){rec(typeof input==='string'?input:(input&&input.url)||'', 'fetch');return old.apply(this,arguments)}};"
             "if(window.XMLHttpRequest){const old=XMLHttpRequest.prototype.open;XMLHttpRequest.prototype.open=function(m,u){rec(u,'xhr');return old.apply(this,arguments)}};"
             "})()";
}

static NSMutableURLRequest *nx_request(NSURL *url, const std::string &cookie,
                                const nxweb::Request *request, NSTimeInterval timeout) {
    NSMutableURLRequest *requestObj = [NSMutableURLRequest requestWithURL:url
                                                              cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
                                                          timeoutInterval:timeout];
    [requestObj setValue:@"*/*" forHTTPHeaderField:@"Accept"];
    [requestObj setValue:@"ja,en-US;q=0.8,en;q=0.7" forHTTPHeaderField:@"Accept-Language"];
    // WKWebView の cookie store と NSURLSession は共有しないため、
    // 承認済みのブラウザ Cookie を request header に明示する。
    if (cookie.size()) [requestObj setValue:nx_string(cookie) forHTTPHeaderField:@"Cookie"];
    if (request && request->length) {
        const uint64_t last = request->offset + request->length - 1;
        NSString *range = [NSString stringWithFormat:@"bytes=%llu-%llu",
                           (unsigned long long)request->offset, (unsigned long long)last];
        [requestObj setValue:range forHTTPHeaderField:@"Range"];
    }
    return requestObj;
}

static void nx_pump_until(BOOL (^finished)(void), NSTimeInterval seconds) {
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:seconds];
    while (!finished() && [deadline timeIntervalSinceNow] > 0) {
        NSDate *tick = [NSDate dateWithTimeIntervalSinceNow:0.025];
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:tick];
    }
}

namespace nxweb {

bool native_available() { return true; }

Response native_fetch(Request &request, const std::string &cookie, int timeout_seconds) {
    Response result;
    @autoreleasepool {
        if (request.cancelled->load()) {
            result.error = "cancelled";
            return result;
        }
        // native_fetch は scheduler の worker thread で呼ばれる。
        // NSApplication は main thread だけで使い、ここでは起動しない。
        NSURL *url = [NSURL URLWithString:nx_string(request.url)];
        if (!url || !url.scheme || !url.host) {
            result.error = "invalid URL";
            return result;
        }
        if (request.length && request.length - 1 > UINT64_MAX - request.offset) {
            result.error = "range overflow";
            return result;
        }
        NXDataLoader *loader = [[NXDataLoader alloc]
            initWithCancel:request.cancelled maxBytes:request.max_bytes];
        NSURLSessionConfiguration *configuration = [NSURLSessionConfiguration defaultSessionConfiguration];
        configuration.timeoutIntervalForRequest = timeout_seconds > 0 ? timeout_seconds : 10.0;
        configuration.timeoutIntervalForResource = timeout_seconds > 0 ? timeout_seconds : 10.0;
        configuration.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
        NSOperationQueue *queue = [NSOperationQueue new];
        queue.maxConcurrentOperationCount = 1;
        NSURLSession *session = [NSURLSession sessionWithConfiguration:configuration
                                                              delegate:loader
                                                         delegateQueue:queue];
        NSURLSessionDataTask *task = [session dataTaskWithRequest:
            nx_request(url, cookie, &request, configuration.timeoutIntervalForRequest)];
        [task resume];
        NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:
            configuration.timeoutIntervalForRequest + 1.0];
        while (!loader->_finished && [deadline timeIntervalSinceNow] > 0) {
            if (request.cancelled->load()) [task cancel];
            if (dispatch_semaphore_wait(loader->_semaphore,
                    dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.05 * NSEC_PER_SEC))) == 0) break;
        }
        const BOOL timed_out = !loader->_finished;
        if (timed_out) {
            [task cancel];
            [loader finish];
        }
        [task cancel];
        [session invalidateAndCancel];
        result.status = (int)loader.status;
        result.body.assign(static_cast<const char *>(loader.data.bytes), loader.data.length);
        result.effective_url = loader.effectiveURL ? loader.effectiveURL.UTF8String : request.url;
        result.content_type = loader.contentType ? loader.contentType.UTF8String : "";
        result.error = loader.errorText ? loader.errorText.UTF8String : "";
        if (timed_out && result.error.empty()) result.error = "request timeout";
        result.truncated = loader.truncated;
        if (request.cancelled->load()) result.error = "cancelled";
    }
    return result;
}

Inspection inspect_browser(const std::string &url, const std::string &cookie,
                           int timeout_seconds, std::string &error) {
    Inspection result;
    result.url = url;
    @autoreleasepool {
        [NSApplication sharedApplication];
        NSURL *pageURL = [NSURL URLWithString:nx_string(url)];
        if (!pageURL || !pageURL.scheme || !pageURL.host) {
            error = "invalid URL";
            return result;
        }
        WKWebViewConfiguration *configuration = [WKWebViewConfiguration new];
        configuration.preferences.javaScriptCanOpenWindowsAutomatically = NO;
        configuration.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
        WKUserContentController *controller = [WKUserContentController new];
        WKUserScript *instrument = [[WKUserScript alloc]
            initWithSource:nx_instrumentation_script() injectionTime:WKUserScriptInjectionTimeAtDocumentStart
         forMainFrameOnly:YES];
        [controller addUserScript:instrument];
        configuration.userContentController = controller;
        WKWebView *web = [[WKWebView alloc] initWithFrame:NSMakeRect(0, 0, 1280, 900)
                                            configuration:configuration];
        NXInspectLoader *loader = [NXInspectLoader new];
        loader.effective = pageURL.absoluteString;
        web.navigationDelegate = loader;
        [web loadRequest:nx_request(pageURL, cookie, nullptr, timeout_seconds > 0 ? timeout_seconds : 10.0)];
        nx_pump_until(^BOOL{ return loader.finished; }, timeout_seconds > 0 ? timeout_seconds : 10.0);
        if (!loader.finished) {
            [web stopLoading];
            error = loader.errorText ? loader.errorText.UTF8String : "browser inspection timeout";
        } else if (loader.errorText) {
            error = loader.errorText.UTF8String;
        }
        result.url = loader.effective ? loader.effective.UTF8String : url;
        result.json = loader.json ? loader.json.UTF8String : "";
        // JSON の html を静的フォールバック用に取り出す。
        if (!result.json.empty()) {
            nx_json_t *root = nx_json_parse(result.json.data(), result.json.size());
            if (root) {
                const nx_json_t *html = nx_json_get(root, "html");
                if (html && nx_json_is(html, NX_JSON_STR)) result.html = nx_json_str(html);
                nx_json_free(root);
            }
        }
        if (result.html.empty() && loader.html) result.html = loader.html.UTF8String;
        web.navigationDelegate = nil;
        [web stopLoading];
    }
    return result;
}

} // namespace nxweb

#endif /* __APPLE__ */
