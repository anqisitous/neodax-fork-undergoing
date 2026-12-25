// browser.mm — WKWebView を使う画面なしブラウザ取得部品。
// HTML取得後にブラウザエンジンが JavaScript を実行し、実行後の DOM を返す。
// 名前解決・TLS・圧縮・redirect は WebKit に任せる。
#import <AppKit/AppKit.h>
#import <WebKit/WebKit.h>
#include <cstdlib>
#include <cstring>
#include <string>

@interface NBPageLoader : NSObject <WKNavigationDelegate>
@property(nonatomic) BOOL finished;
@property(nonatomic) int redirects;
@property(nonatomic, copy) NSString* effective;
@property(nonatomic, copy) NSString* html;
@property(nonatomic, copy) NSString* errorText;
@property(nonatomic, copy) NSString* searchTerm;
@property(nonatomic) BOOL searchAttempted;
@property(nonatomic) int searchPolls;
- (void)readDOM:(WKWebView*)webView;
- (void)pollSearchResults:(WKWebView*)webView;
@end

@implementation NBPageLoader
- (void)webView:(WKWebView*)webView didReceiveServerRedirectForProvisionalNavigation:(WKNavigation*)navigation {
    (void)navigation;
    self.redirects++;
    self.effective = webView.URL.absoluteString;
}
- (void)webView:(WKWebView*)webView didFinishNavigation:(WKNavigation*)navigation {
    (void)navigation;
    self.effective = webView.URL.absoluteString;
    if(self.searchTerm.length && !self.searchAttempted) {
        self.searchAttempted = YES;
        NSArray* terms = @[self.searchTerm];
        NSData* encoded = [NSJSONSerialization dataWithJSONObject:terms options:0 error:nil];
        NSString* json = [[NSString alloc] initWithData:encoded encoding:NSUTF8StringEncoding];
        NSString* script = [NSString stringWithFormat:@"(()=>{"
          "const term=(%@)[0];"
          "const xs=[...document.querySelectorAll('input,textarea,[role=searchbox]')]; let best=null, score=-1;"
          "for(const x of xs){ const f=x.form||x.closest('[role=search]');"
          "const t=(x.type||'').toLowerCase(), n=((x.name||'')+' '+(x.id||'')).toLowerCase(),"
          "h=((x.placeholder||'')+' '+(x.getAttribute('aria-label')||'')).toLowerCase();"
          "if(['hidden','password','email','checkbox','radio','submit','button'].includes(t)) continue;"
          "let s=(t==='search'?10:0)+(/(^|\\W)(q|query|search|keyword|word)(\\W|$)/.test(n)?8:0)"
          "+(/search|検索|キーワード|keyword/.test(h)?6:0);"
          "if(s>score){score=s;best={f,x};} }"
          "if(!best||score<5) return false;"
          "const proto=best.x.tagName==='TEXTAREA'?HTMLTextAreaElement.prototype:HTMLInputElement.prototype;"
          "const setter=Object.getOwnPropertyDescriptor(proto,'value')?.set;"
          "if(setter) setter.call(best.x,term); else best.x.value=term;"
          "if(!best.x.name) best.x.name='q';"
          "best.x.dispatchEvent(new Event('input',{bubbles:true}));"
          "best.x.dispatchEvent(new Event('change',{bubbles:true}));"
          "if(best.f&&best.f.requestSubmit){const submit=best.f.querySelector('button[type=submit],input[type=submit]');best.f.requestSubmit(submit||undefined);return true;}"
          "let node=best.x, button=null; for(let i=0;i<5&&node&&!button;i++,node=node.parentElement) button=node.querySelector('button,[role=button]');"
          "if(button){button.click();return true;}"
          "best.x.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',code:'Enter',bubbles:true}));"
          "best.x.dispatchEvent(new KeyboardEvent('keyup',{key:'Enter',code:'Enter',bubbles:true}));"
          "const u=new URL(location.href);u.searchParams.set(best.x.name||'q',term);location.href=u.href;return true;})()", json ?: @"[]"];
        [webView evaluateJavaScript:script completionHandler:^(id value, NSError* error) {
            BOOL submitted = !error && [value respondsToSelector:@selector(boolValue)] && [value boolValue];
            if(!submitted) { [self readDOM:webView]; return; }
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.5 * NSEC_PER_SEC)),
                           dispatch_get_main_queue(), ^{ if(!self.finished) [self pollSearchResults:webView]; });
        }];
        return;
    }
    if(self.searchTerm.length && self.searchAttempted) {
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(0.5 * NSEC_PER_SEC)),
                       dispatch_get_main_queue(), ^{ if(!self.finished) [self pollSearchResults:webView]; });
        return;
    }
    [self readDOM:webView];
}
- (void)pollSearchResults:(WKWebView*)webView {
    if(self.finished) return;
    [webView evaluateJavaScript:@"(()=>{const t=document.body?document.body.innerText:'';"
        "return t.includes('Loading...')||!!document.querySelector('[aria-busy=\"true\"]');})()"
              completionHandler:^(id value, NSError* error) {
        BOOL busy=!error&&[value respondsToSelector:@selector(boolValue)]&&[value boolValue];
        if(busy&&self.searchPolls<6){
            self.searchPolls++;
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW,(int64_t)(500*NSEC_PER_MSEC)),
                           dispatch_get_main_queue(), ^{ [self pollSearchResults:webView]; });
        } else [self readDOM:webView];
    }];
}
- (void)readDOM:(WKWebView*)webView {
    if(self.finished) return;
    self.effective = webView.URL.absoluteString;
    [webView evaluateJavaScript:@"(()=>{const d=document.documentElement?document.documentElement.outerHTML:'';"
        "const es=performance.getEntriesByType('resource').map(e=>[e.name,e.initiatorType||'',"
        "Math.round(e.duration),e.responseStatus||0].join('\\t'));"
        "return d+'\\n<!--NEODAX-NETWORK-START\\n'+es.join('\\n')+'\\nNEODAX-NETWORK-END-->';})()"
              completionHandler:^(id value, NSError* error) {
        if(error) self.errorText = error.localizedDescription;
        else if([value isKindOfClass:[NSString class]]) self.html = value;
        self.finished = YES;
    }];
}
- (void)webView:(WKWebView*)webView didFailNavigation:(WKNavigation*)navigation withError:(NSError*)error {
    (void)webView; (void)navigation;
    self.errorText = error.localizedDescription;
    self.finished = YES;
}
- (void)webView:(WKWebView*)webView didFailProvisionalNavigation:(WKNavigation*)navigation withError:(NSError*)error {
    (void)webView; (void)navigation;
    self.errorText = error.localizedDescription;
    self.finished = YES;
}
@end

static void nb_pump_until(NBPageLoader* loader, NSTimeInterval seconds) {
    NSDate* deadline = [NSDate dateWithTimeIntervalSinceNow:seconds];
    while(!loader.finished && [deadline timeIntervalSinceNow] > 0) {
        NSDate* tick = [NSDate dateWithTimeIntervalSinceNow:0.025];
        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:tick];
    }
}

static char* nb_fetch_inner(const char* url_c, const char* cookie,
                            const char* search_c,
                            char* effective, size_t effsz,
                            int* nredir, size_t* outlen) {
    @autoreleasepool {
        if(!url_c || !*url_c) return nullptr;
        [NSApplication sharedApplication];
        NSURL* url = [NSURL URLWithString:[NSString stringWithUTF8String:url_c]];
        if(!url || !url.scheme || !url.host) return nullptr;

        WKWebViewConfiguration* config = [WKWebViewConfiguration new];
        config.preferences.javaScriptCanOpenWindowsAutomatically = NO;
        config.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
        WKWebView* web = [[WKWebView alloc] initWithFrame:NSMakeRect(0, 0, 1280, 900)
                                            configuration:config];
        NBPageLoader* loader = [NBPageLoader new];
        loader.effective = url.absoluteString;
        if(search_c && search_c[0])
            loader.searchTerm = [NSString stringWithUTF8String:search_c];
        web.navigationDelegate = loader;

        NSMutableURLRequest* request = [NSMutableURLRequest requestWithURL:url
            cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:10.0];
        [request setValue:@"text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8"
          forHTTPHeaderField:@"Accept"];
        [request setValue:@"ja,en-US;q=0.8,en;q=0.7" forHTTPHeaderField:@"Accept-Language"];
        if(cookie && cookie[0])
            [request setValue:[NSString stringWithUTF8String:cookie] forHTTPHeaderField:@"Cookie"];
        [web loadRequest:request];
        nb_pump_until(loader, 10.0);
        if(!loader.finished) [web stopLoading];

        NSString* endURL = loader.effective ?: url.absoluteString;
        if(effective && effsz) {
            const char* text = endURL.UTF8String ?: url_c;
            std::strncpy(effective, text, effsz - 1);
            effective[effsz - 1] = 0;
        }
        if(nredir) *nredir = loader.redirects;
        NSData* data = [loader.html dataUsingEncoding:NSUTF8StringEncoding];
        web.navigationDelegate = nil;
        [web stopLoading];
        if(!data || data.length == 0) return nullptr;
        if(outlen) *outlen = data.length;
        char* out = (char*)std::malloc(data.length + 1);
        if(!out) return nullptr;
        std::memcpy(out, data.bytes, data.length);
        out[data.length] = 0;
        return out;
    }
}

extern "C" char* nb_fetch(const char* url_c,
                          char* effective, size_t effsz,
                          int* nredir, size_t* outlen) {
    return nb_fetch_inner(url_c, nullptr, nullptr, effective, effsz, nredir, outlen);
}

extern "C" char* nb_fetch_cookie(const char* url_c, const char* cookie,
                                 char* effective, size_t effsz,
                                 int* nredir, size_t* outlen) {
    return nb_fetch_inner(url_c, cookie, nullptr, effective, effsz, nredir, outlen);
}

extern "C" char* nb_search(const char* url_c, const char* term_c,
                            char* effective, size_t effsz,
                            int* nredir, size_t* outlen) {
    return nb_fetch_inner(url_c, nullptr, term_c, effective, effsz, nredir, outlen);
}
