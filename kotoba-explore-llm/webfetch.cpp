// webfetch.cpp — 「調べたい語 → 取得した文脈」をデータとして落とす取得器。
//
// 役割: queries.rest (SEARCH 語、任意で GET URL) を読み、
//       web から文脈を取って context.hex に書く。**解釈はしない**。
//       文脈をどう使うかは既存の解釈器 (essay.cpp / think.cpp) が読む。
//
// context.hex: (語 (URL (タイトル) (本文)) (選択理由))。葉はすべて hex。
// 括弧は依存階層だけを示し、タイトル・本文のラベル文は付けない。
//
// v4 — ミニ検索エンジン:
//   1. Qiita/Ameba、または crawl_seeds.tsv の起点ページから検索欄を探す。
//      ブラウザJSで検索を試し、フォームがないときはJS設定中の検索入口を探す。
//   2. 検索結果や記事の a href をたどり、最大 6 ページを走査する。
//   3. 取得ページは 1 URL/title ごとの page_records/*.rest に保存する。
//      URL・タイトル・本文を IN/OUT で結び、--lookup が URL/title を検索する。
//      実際に見えた向き付きリンクは **web_edges.tsv** に残る。
//   3. ランキング: BM25 風 (TF-IDF: 語がそのページに多く出る × 珍しい語で
//      ヒットしたほど強い) + 被リンク数 (PageRank の最低限の代用)。
//      最上位ページの本文が文脈になる。選択理由に内訳を残す。
//
// 取得の実装: 自前のブラウザ部品 browser.mm (WKWebView)。
// **curl / dig は使わない**。WebKit のブラウザ経由で取得する。
// context.hex には書かず、取得済みの断片を failed.tsv に残して essay --failed へ渡す。
//
// 使い方: make webfetch && ./webfetch
// 索引検索: ./webfetch --lookup "URL またはページタイトル"
// 動画: ./webfetch --video --url URL --offset N --bytes N
// Web:  ./webfetch --web-scrape --url URL --plan
// Range の仕様参考: RFC 8216 (EXT-X-BYTERANGE)、DASH SegmentURL/mediaRange。
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <mutex>
#include <map>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <sys/stat.h>
#include "logfmt.hpp"
#include "chain.hpp"
#include "hexio.hpp"
#include "query_rest.hpp"
#include "integration/web/nx_web.hpp"
#include "integration/web/nx_video.hpp"

using std::string;
using std::vector;

// 追記系のファイル (context/chains/frontier/log/索引) を守る鍵は 1 本。
// 読み専のもの (read_urls の表) は守らない (競わない)。
static std::mutex io_mu;

static string strip_html(string h){
    string out; bool skip=false;
    for(size_t i=0;i<h.size();){
        // title は別列で保存するため、本文には混ぜない。
        if(h.compare(i,7,"<title>")==0 || h.compare(i,7,"<title ")==0){
            size_t e=h.find("</title>",i);
            if(e==string::npos) break;
            i=e+8; continue;
        }
        // HTML のブロック境界を改行として残す。段落やリストを一文に潰さない。
        if(h[i]=='<' && i+1<h.size()){
            size_t n=i+1;
            const bool closing=h[n]=='/';
            if(closing) n++;
            size_t e=n;
            while(e<h.size()&&std::isalpha((unsigned char)h[e])) e++;
            string tag=h.substr(n,e-n);
            static const std::set<string> blocks={"p","div","section","article","main","h1","h2","h3","h4","h5","h6","li","ul","ol","blockquote","pre","table","tr","br"};
            if(blocks.count(tag)){
                out+='\n';
                if(!closing&&tag.size()==2&&tag[0]=='h'&&tag[1]>='1'&&tag[1]<='6')
                    out+=string((size_t)(tag[1]-'0'),'#')+" ";
            }
        }
        // ナビゲーション等の構造ブロックは中身ごと捨てる (サイト固有の
        // 文字列には依存しない。HTML の構造タグだけで判定する)
        if(h.compare(i,5,"<nav ")==0||h.compare(i,5,"<nav>")==0
           ||h.compare(i,8,"<header ")==0||h.compare(i,8,"<header>")==0
           ||h.compare(i,8,"<footer ")==0||h.compare(i,8,"<footer>")==0
           ||h.compare(i,4,"<scr")==0||h.compare(i,4,"<sty")==0){
            // タグ名を取り (英数字のみ)、対応する閉じタグまでまとめて捨てる
            size_t n=i+1;
            while(n<h.size()&&(isalnum((unsigned char)h[n]))) n++;
            string tag=h.substr(i+1,n-i-1);
            size_t e=h.find("</"+tag,i);
            if(e==string::npos) break;
            i=e+tag.size()+3; continue;
        }
        if(h[i]=='<'){ skip=true; i++; continue; }
        if(h[i]=='>'){ skip=false; i++; continue; }
        if(!skip){
            if(h.compare(i,6,"&quot;")==0){ out+='"'; i+=6; continue; }
            if(h.compare(i,5,"&amp;")==0){ out+='&'; i+=5; continue; }
            if(h.compare(i,4,"&lt;")==0){ out+='<'; i+=4; continue; }
            if(h.compare(i,4,"&gt;")==0){ out+='>'; i+=4; continue; }
            out+=h[i];
        }
        i++;
    }
    return out;
}

static string extract_page_title(const string& html){
    size_t p=html.find("<title");
    if(p==string::npos) return "";
    p=html.find('>',p);
    if(p==string::npos) return "";
    size_t e=html.find("</title>",p+1);
    if(e==string::npos) return "";
    string title=strip_html(html.substr(p+1,e-p-1));
    size_t b=title.find_first_not_of(" \t\r\n"), z=title.find_last_not_of(" \t\r\n");
    return b==string::npos?string():title.substr(b,z-b+1);
}

// 品質しきい値: 実質文字 80 未満、または異なり文字 20 未満 (雛形・同じ語の
// 繰り返し) は文脈として落とす。
static bool context_ok(const string& s,int* subst_out){
    int subst=0;
    bool seen[256]={false};
    int distinct=0;
    for(size_t i=0;i<s.size();){
        unsigned char c=(unsigned char)s[i];
        int len=(c<0x80)?1:((c&0xE0)==0xC0?2:((c&0xF0)==0xE0?3:4));
        if(!seen[c]){seen[c]=true;distinct++;}
        if(c<0x80){
            if((c>='0'&&c<='9')||(c>='a'&&c<='z')||(c>='A'&&c<='Z')) subst++;
        }else subst++;
        i+=(size_t)len;
    }
    if(subst_out) *subst_out=subst;
    return subst>=80&&distinct>=20;
}

// HTML ソース向けの boilerplate 剥き (v2 から): 改行ごとに分け、実質文字が
// 20 未満の行 (nav 装飾・見出しの断片・空行) を捨てる。DOM 解釈ではなく
// 行単位のデータフィルタで、サイト構造には依存しない。
static string strip_boilerplate(string h){
    string text=strip_html(h);
    string out;
    size_t p=0;
    while(p<text.size()){
        size_t e=text.find('\n',p); if(e==string::npos) e=text.size();
        string line=text.substr(p,e-p); p=e+1;
        string t; bool sp=false;
        for(char c:line){
            if(c==' '||c=='\t'||c=='\r'){ sp=true; continue; }
            if(sp&&t.size()) t+=' ';
            sp=false; t+=c;
        }
        // 短い段落や見出しも残す。文脈全体の品質は後段で判定する。
        if(t.empty()) continue;
        // JS や JSON の断片の行は本文ではない (nav と同じく捨てる)
        if(t.find("function(")!=string::npos||t.find("window.")!=string::npos
           ||t.find("});")!=string::npos) continue;
        // JSON/JS 設定行 (RLSTATE={...} など): かなを 1 字も含まず { を
        // 含む行は散文ではない。日本語 corpus 前提のデータフィルタ
        { int kana=0;
          for(size_t i=0;i<t.size();){
              int l=(unsigned char)t[i]<0x80?1:((t[i]&0x20)?3:2);
              if(l==3&&t.compare(i,3,"ぁ")>=0&&t.compare(i,3,"ん")<=0) kana++;
              i+=(size_t)l; }
          if(kana==0&&t.find('{')!=string::npos) continue; }
        out+=t+"\n";
    }
    return out;
}

// ---- 文脈エンジンのログ ----
// 書き込みの整形 (単位・文末・4 列の形) は logfmt.hpp の log_fact が担う。
// **うまくいったことは書かない**。必要な情報が手に入らなかったとき
// (取得失敗・語が本文になし・検索源が壊れている) だけがログになる。
// 読むのは logscan (ログ分析エンジン)。findings が次の queries.rest に
// 繋がる。

// ---- ブラウザ取得部品 (browser.mm) ----
// WKWebView が JS を実行した後の DOM を返し、DNS/TLS/redirect も処理する。
extern "C" char* nb_fetch(const char* url, char* effective, size_t effsz,
                          int* nredir, size_t* outlen);
extern "C" char* nb_fetch_cookie(const char* url, const char* cookie,
                                 char* effective, size_t effsz,
                                 int* nredir, size_t* outlen);
extern "C" char* nb_search(const char* url, const char* term,
                            char* effective, size_t effsz,
                            int* nredir, size_t* outlen);
static string curl_escape(const string& s);

// cookie.tsv (<host>\t<cookie>) を 1 回読む。ログインが必要なサイトだけ
// Cookie を付ける (minigoogle が Brave のセッションをそのまま使う形)。
// このファイルが無ければ今までどおり素で取る — 経路は増えない。
static std::map<string,string> g_cookies;
static bool g_cookies_loaded=false;
static const string cookie_for(const string& url){
    if(!g_cookies_loaded){
        g_cookies_loaded=true;
        g_cookies=nxweb::load_cookie_tsv("cookie.tsv");
        // browser_path.tsv があって cookie.tsv が無いときは、Python ではなく
        // neodax の native reader で同じ hex 形式を作る。
        if(g_cookies.empty()){
            const string browser=nxweb::browser_path_from_file();
            if(!browser.empty()){
                string error;
                nxweb::read_browser_cookies(browser,"","cookie.tsv",error);
                g_cookies=nxweb::load_cookie_tsv("cookie.tsv");
            }
        }
    }
    return nxweb::cookie_for_url(url,g_cookies);
}

// WKWebView Performance API が見た subresource/fetch URL を保存する。
// network_requests.tsv: hex(page URL), hex(request URL), hex(initiator), duration ms, status
static string record_browser_trace(const string& page,string html){
    const string marker="\n<!--NEODAX-NETWORK-START\n";
    size_t begin=html.rfind(marker); if(begin==string::npos) return html;
    size_t end=html.find("\nNEODAX-NETWORK-END-->",begin+marker.size());
    if(end==string::npos) return html;
    string rows=html.substr(begin+marker.size(),end-(begin+marker.size()));
    static bool loaded=false; static std::set<string> seen;
    std::lock_guard<std::mutex> lk(io_mu);
    if(!loaded){
        loaded=true;
        if(FILE* old=fopen("network_requests.tsv","rb")){
            char row[16384];
            while(fgets(row,sizeof(row),old)){
                string line(row); size_t a=line.find('\t'), b=a==string::npos?a:line.find('\t',a+1);
                if(a==string::npos||b==string::npos) continue;
                size_t c=line.find('\t',b+1);
                seen.insert(hex_decode(line.substr(0,a))+"\t"+hex_decode(line.substr(a+1,b-a-1))
                    +"\t"+hex_decode(line.substr(b+1,c==string::npos?string::npos:c-b-1)));
            }
            fclose(old);
        }
    }
    FILE* f=fopen("network_requests.tsv","ab");
    if(f){
        size_t p=0;
        while(p<rows.size()){
            size_t e=rows.find('\n',p); if(e==string::npos) e=rows.size();
            string row=rows.substr(p,e-p); p=e+1;
            size_t t1=row.find('\t'), t2=t1==string::npos?t1:row.find('\t',t1+1);
            size_t t3=t2==string::npos?t2:row.find('\t',t2+1);
            if(t1==string::npos||t2==string::npos) continue;
            string url=row.substr(0,t1), initiator=row.substr(t1+1,t2-t1-1);
            string key=page+"\t"+url+"\t"+initiator;
            if(!seen.insert(key).second) continue;
            string duration=row.substr(t2+1,t3==string::npos?string::npos:t3-t2-1);
            string status=t3==string::npos?"0":row.substr(t3+1);
            std::fprintf(f,"%s\t%s\t%s\t%s\t%s\n",hex_encode(page).c_str(),
                hex_encode(url).c_str(),hex_encode(initiator).c_str(),duration.c_str(),status.c_str());
        }
        fclose(f);
    }
    return html.substr(0,begin);
}

// URL を 1 枚取る (150KB 打ち切りは nb_fetch 側)。失敗は空文字。
static string http_get(const string& url){
    size_t n=0;
    const string ck=cookie_for(url);
    char* p=ck.empty()?nb_fetch(url.c_str(),nullptr,0,nullptr,&n)
                      :nb_fetch_cookie(url.c_str(),ck.c_str(),nullptr,0,nullptr,&n);
    if(!p) return "";
    string out(p,n);
    free(p);
    return record_browser_trace(url,std::move(out));
}
// 起点ページの検索フォームをブラウザ内 JS から探し、語を入れて送信する。
static string browser_search(const string& url,const string& term,string* effective){
    char eff[2048]={0}; int nr=0; size_t n=0;
    char* p=nb_search(url.c_str(),term.c_str(),eff,sizeof(eff),&nr,&n);
    if(!p) return "";
    string out(p,n); free(p);
    string landed=eff[0]?eff:url;
    out=record_browser_trace(landed,std::move(out));
    // Some JS search forms omit the input name and submit a bare '?'. Retry the
    // same public route with the conventional q parameter if no result URL formed.
    if(!term.empty()&&!landed.empty()&&landed.back()=='?'){
        string fallback=landed+"q="+curl_escape(term);
        char retry_eff[2048]={0}; int retry_redirs=0; size_t retry_size=0;
        char* retry=nb_search(fallback.c_str(),term.c_str(),retry_eff,sizeof(retry_eff),
                              &retry_redirs,&retry_size);
        string candidate=retry?string(retry,retry_size):string();
        if(retry) free(retry);
        candidate=record_browser_trace(retry_eff[0]?retry_eff:fallback,std::move(candidate));
        if(candidate.size()>200&&candidate.find(term)!=string::npos){
            landed=retry_eff[0]?retry_eff:fallback; out.swap(candidate);
        }
    }
    if(effective) *effective=landed;
    return record_browser_trace(landed,std::move(out));
}

// WKWebView はメインスレッドのイベントループが必要なので、取得は直列に行う。
static string fetch_html_url(const string& url);   // 通信先の記録つき (前方宣言)

// URL を取る。**ブラウザで直接開いたのと同じ設定**で話す (nb_fetch 内)。
// 通信先の記録つき: 最終到達先と回数を redirects.tsv に残す。サーバーが
// どこに導いたかが後から検査できる。
static string fetch_html(const string& url,string* effective,int* nredir){
    char eff[2048]; int nr=0; size_t n=0;
    const string ck=cookie_for(url);
    char* p=ck.empty()?nb_fetch(url.c_str(),eff,sizeof(eff),&nr,&n)
                      :nb_fetch_cookie(url.c_str(),ck.c_str(),eff,sizeof(eff),&nr,&n);
    {   std::lock_guard<std::mutex> lk(io_mu);   // 並列の語から同時に書かれる
        FILE* rf=fopen("redirects.tsv","ab");
        if(rf){ std::fprintf(rf,"%s\t%s\t%d\n",url.c_str(),p?eff:url.c_str(),nr);
                fclose(rf); }
    }
    if(effective) *effective=p?eff:url;
    if(nredir) *nredir=nr;
    if(!p) return "";
    string out(p,n);
    free(p);
    return record_browser_trace(p?eff:url,std::move(out));
}

// トークン化 (転置索引の共通部品): ASCII の語 (小文字化) と、
// 日本語 (かな/漢字などマルチバイト連なり) の 2 グラム。query と
// ページ本文の両方に同じ関数を使う。
static std::map<string,int> tokenize(const string& text){
    std::map<string,int> tf;
    string word;            // ASCII 語 (小文字化)
    string mb;              // マルチバイトの連なり
    auto flush_word=[&]{ if(!word.empty()){ tf[word]++; word.clear(); } };
    auto flush_mb=[&]{
        if(mb.empty()) return;
        // 日本語の 2 グラム (1 字で終わる連なりは 1 グラム)
        for(size_t i=0;i<mb.size();){
            int l1=(unsigned char)mb[i]<0x80?1:((mb[i]&0x20)?3:2);
            if(i+l1*2<=mb.size()){
                int l2=(unsigned char)mb[i+l1]<0x80?1:((mb[i+l1]&0x20)?3:2);
                tf[mb.substr(i,l1+l2)]++;
                i+=(size_t)l1;
            }else{ tf[mb.substr(i)]++; i+=(size_t)l1; }
        }
        mb.clear();
    };
    for(size_t i=0;i<text.size();){
        unsigned char c=(unsigned char)text[i];
        if((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'){ flush_mb(); word+=(char)(c>='A'&&c<='Z'?c+32:c); i++; }
        else if(c>='A'&&c<='Z'){ flush_mb(); word+=(char)(c+32); i++; }
        else if(c>=0x80){ flush_word(); int len=(c&0x20)?3:2; mb+=text.substr(i,(size_t)len); i+=(size_t)len; }
        else { flush_word(); flush_mb(); i++; }
    }
    flush_word(); flush_mb();
    return tf;
}

// JS が async で受け取る先の抽出 (v5): ページは fetch() や
// XMLHttpRequest.open() で他のページ / API を非同期に受け取ることがある。
// JS を実行しない代わりに、ソース中の通信先らしき文字列を静的に拾い、
// **js_async.tsv (出元URL \t 通信先)** にデータとして保存する。
// 記録だけ行い、戻り値でクロール候補を増やさない。
static string to_abs(const string& u,const string& base_url){
    if(u.compare(0,4,"http")==0) return u;
    if(!u.empty()&&u[0]=='/')
        return base_url.substr(0,base_url.find('/',8))+u;
    return "";
}
static void extract_async(const string& html,const string& base_url){
    static std::set<string> logged;   // 同じ (出元, 通信先) は 1 回だけ記録
    static const char* keys[]={"fetch(",".open(","url:","endpoint","action=\"","src=\""};
    for(const char* k:keys){
        size_t p=0;
        while((p=html.find(k,p))!=string::npos){
            p+=strlen(k);
            // 直近の引用符で囲まれた文字列を拾う (40 文字以内に開始がある)
            size_t q=html.find_first_of("\"'",p);
            if(q==string::npos||q-p>40) continue;
            char qc=html[q];
            size_t e=q+1;
            while(e<html.size()){
                if(html[e]=='\\'){ e+=2; continue; }
                if(html[e]==qc) break;
                e++;
            }
            string s=html.substr(q+1,e-q-1);
            p=e+1;
            if(s.size()<4||s.size()>300) continue;
            if(s.find(' ')!=string::npos) continue;
            if(s.compare(0,4,"http")!=0&&s[0]!='/') continue;
            if(s.find("w3.org")!=string::npos) continue;   // XML 名前空間を除く
            string abs=to_abs(s,base_url);
            if(abs.empty()) continue;
            if(logged.insert(base_url+"\t"+abs).second){
                std::lock_guard<std::mutex> lk(io_mu);
                FILE* jf=fopen("js_async.tsv","ab");
                if(jf){ std::fprintf(jf,"%s\t%s\n",base_url.c_str(),abs.c_str()); fclose(jf); }
            }
        }
    }
}

// href を現在ページ基準で絶対 URL にする。サイト内の相対リンクも辿る。
static string resolve_href(string u,const string& base){
    while(!u.empty()&&(u.front()==' '||u.front()=='\t'||u.front()=='\n')) u.erase(u.begin());
    while(!u.empty()&&(u.back()==' '||u.back()=='\t'||u.back()=='\n')) u.pop_back();
    if(u.empty()||u[0]=='#'||u.rfind("javascript:",0)==0||u.rfind("mailto:",0)==0) return "";
    if(u.rfind("//",0)==0) u="https:"+u;
    if(u.rfind("http://",0)!=0&&u.rfind("https://",0)!=0){
        size_t scheme=base.find("://"); if(scheme==string::npos) return "";
        size_t slash=base.find('/',scheme+3);
        string origin=slash==string::npos?base:base.substr(0,slash);
        if(u[0]=='/') u=origin+u;
        else {
            string dir=slash==string::npos?base:base.substr(0,base.rfind('/')+1);
            u=dir+u;
        }
    }
    size_t hash=u.find('#'); if(hash!=string::npos) u.resize(hash);
    return u;
}

// href の抽出結果はクロール候補と有向辺の両方に使う。
static vector<string> extract_links(const string& html,const string& base=""){
    vector<string> out; std::set<string> seen;
    size_t p=0;
    while((p=html.find('<',p))!=string::npos){
        size_t tag_end=html.find('>',p); if(tag_end==string::npos) break;
        if(p+2>tag_end||std::tolower((unsigned char)html[p+1])!='a'
           ||(p+2<tag_end&&std::isalnum((unsigned char)html[p+2]))){ p=tag_end+1; continue; }
        string tag=html.substr(p,tag_end-p+1);
        size_t h=tag.find("href=");
        if(h==string::npos){ p=tag_end+1; continue; }
        h+=5; if(h>=tag.size()){ p=tag_end+1; continue; }
        char quote=tag[h];
        if(quote=='\"'||quote==39) h++;
        else quote=' ';
        size_t e=quote==' '?tag.find_first_of(" >\r\n",h):tag.find(quote,h);
        if(e==string::npos){ p=tag_end+1; continue; }
        string raw=tag.substr(h,e-h);
        size_t amp=0; while((amp=raw.find("&amp;",amp))!=string::npos) raw.replace(amp,5,"&");
        string u=resolve_href(raw,base);
        p=tag_end+1;
        if(!u.empty()&&seen.insert(u).second) out.push_back(u);
        if(out.size()>=80) break;
    }
    return out;
}

// HTML/inline JS に現れる検索入口を探す。hrefだけでなく、SPAの設定値や
// script内の httpPathSearch / searchBase など公開URLも候補にする。
static vector<string> discover_search_urls(const string& html,const string& base){
    vector<string> out; std::set<string> seen;
    auto add=[&](string u){
        while(!u.empty()&&u.back()=='\\') u.pop_back();
        u=resolve_href(u,base);
        string low=u; std::transform(low.begin(),low.end(),low.begin(),
            [](unsigned char c){ return (char)std::tolower(c); });
        if(!u.empty()&&(low.find("search")!=string::npos||low.find("query")!=string::npos)
           &&seen.insert(u).second&&out.size()<128) out.push_back(u);
    };
    for(const auto& u:extract_links(html,base)) add(u);
    for(size_t p=0;p<html.size()&&out.size()<128;){
        size_t a=html.find("https://",p), b=html.find("http://",p);
        if(a==string::npos) a=html.size(); if(b==string::npos) b=html.size();
        size_t begin=(std::min)(a,b); if(begin==html.size()) break;
        size_t end=html.find_first_of("\"'<> \t\r\n)",begin);
        if(end==string::npos) end=html.size();
        string candidate=html.substr(begin,end-begin);
        size_t amp=0; while((amp=candidate.find("&amp;",amp))!=string::npos) candidate.replace(amp,5,"&");
        add(candidate); p=end+1;
    }
    auto priority=[](const string& u){
        string low=u; std::transform(low.begin(),low.end(),low.begin(),
            [](unsigned char c){ return (char)std::tolower(c); });
        int n=0; size_t scheme=low.find("://"), slash=low.find('/',scheme==string::npos?0:scheme+3);
        string host=scheme==string::npos?low:low.substr(scheme+3,slash==string::npos?string::npos:slash-(scheme+3));
        string path=slash==string::npos?"/":low.substr(slash);
        if(host.rfind("search.",0)==0||host.find(".search.")!=string::npos) n+=1000;
        if(path.find("/search")!=string::npos) n+=200;
        if(path.find("query")!=string::npos||path.find("keyword")!=string::npos) n+=100;
        if(path.find(".js")!=string::npos||path.find(".css")!=string::npos
           ||path.find(".json")!=string::npos||path.find(".xml")!=string::npos) n-=500;
        return n;
    };
    std::stable_sort(out.begin(),out.end(),[&](const string& x,const string& y){ return priority(x)>priority(y); });
    if(out.size()>6) out.resize(6);
    return out;
}

// 読んだページから見えた辺を保存する (URL は hex 化してTSVを壊さない)。
static void save_web_edges(const string& source,const vector<string>& targets){
    if(source.empty()||targets.empty()) return;
    std::lock_guard<std::mutex> lk(io_mu);
    static bool loaded=false; static std::set<string> seen;
    if(!loaded){
        loaded=true;
        if(FILE* old=fopen("web_edges.tsv","rb")){
            char row[8192];
            while(fgets(row,sizeof(row),old)){
                string line(row); size_t tab=line.find('\t'); if(tab==string::npos) continue;
                size_t end=line.find_first_of("\r\n",tab+1);
                seen.insert(hex_decode(line.substr(0,tab))+"\t"+
                    hex_decode(line.substr(tab+1,end==string::npos?string::npos:end-tab-1)));
            }
            fclose(old);
        }
    }
    FILE* f=fopen("web_edges.tsv","ab"); if(!f) return;
    for(const auto& target:targets){
        if(target==source) continue;
        string a=hex_encode(source), b=hex_encode(target);
        if(!seen.insert(source+"\t"+target).second) continue;
        std::fprintf(f,"%s\t%s\n",a.c_str(),b.c_str());
    }
    fclose(f);
}

static vector<string> load_crawl_seeds(){
    vector<string> seeds;
    if(FILE* f=fopen("crawl_seeds.tsv","rb")){
        char line[4096];
        while(fgets(line,sizeof(line),f)){
            string u(line); while(!u.empty()&&(u.back()=='\n'||u.back()=='\r')) u.pop_back();
            if(u.rfind("http://",0)==0||u.rfind("https://",0)==0) seeds.push_back(u);
        }
        fclose(f);
    }
    if(seeds.empty()) seeds={"https://urlscan.io/search/","https://qiita.com/","https://ameblo.jp/"};
    return seeds;
}

// JSON の \uXXXX などを UTF-8 に戻す (opensearch の title はエスケープ
// されたまま来るので、URL にも本文にも使う前に必ず通す)。
static string json_unescape(const string& s){
    string o;
    for(size_t i=0;i<s.size();){
        if(s[i]=='\\'&&i+1<s.size()){
            char e=s[i+1];
            if(e=='n'){ o+='\n'; i+=2; continue; }
            if(e=='t'){ o+='\t'; i+=2; continue; }
            if(e=='"'){ o+='"'; i+=2; continue; }
            if(e=='\\'){ o+='\\'; i+=2; continue; }
            if(e=='/'){ o+='/'; i+=2; continue; }
            if(e=='u'&&i+5<s.size()){
                unsigned cp=0; for(char h:s.substr(i+2,4)){
                    cp<<=4;
                    if(h>='0'&&h<='9') cp|=(unsigned)(h-'0');
                    else if(h>='a'&&h<='f') cp|=(unsigned)(h-'a'+10);
                    else if(h>='A'&&h<='F') cp|=(unsigned)(h-'A'+10);
                }
                if(cp<0x80) o+=(char)cp;
                else if(cp<0x800){ o+=(char)(0xC0|(cp>>6)); o+=(char)(0x80|(cp&0x3F)); }
                else { o+=(char)(0xE0|(cp>>12)); o+=(char)(0x80|((cp>>6)&0x3F)); o+=(char)(0x80|(cp&0x3F)); }
                i+=6; continue;
            }
            o+=s[i]; i++; continue;
        }
        o+=s[i]; i++;
    }
    return o;
}

// ---- 検索源の能動的な追加 (データで足す) ----
// search_sites.tsv: 1 行 = 名前 \t URLの形 (%s が語の位置) \t 判定。
// 判定が空の行は probe_search が試しに打ち込んで判定する。検索源を
// 増やすのは**この TSV に 1 行足すだけ**で、実行経路は増えない。
struct SearchSite { string name, tmpl, verdict; };

// 語を URL の形に当てはめる
static string site_url(const string& tmpl,const string& term){
    size_t p=tmpl.find("%s");
    if(p==string::npos) return tmpl;
    return tmpl.substr(0,p)+term+tmpl.substr(p+2);
}

// 1 サイトを試す: 語を打ち込んで応答が変わるかで「文字入力検索が
// できるか」を機械的に判定する。ありそうもない語 (ノンス) と普通の語
// で応答の大きさを比べ、違えば検索が効いている。
static string probe_search(const SearchSite& s){
    // 自前ブラウザ (browser.mm) で試す。語はそのまま当てる (URL に入る)
    string a=http_get("https://"+site_url(s.tmpl,"日本"));
    string b=http_get("https://"+site_url(s.tmpl,"zxqjkwvノンス"));
    if(a.empty()) return "no:応答なし";
    // 検索フォームの一般形: <input type=text|search>、<form>、
    // button / submit (Enter 送信や CSS のボタンはどれもこの形に落ちる)
    bool form=a.find("<form")!=string::npos
        ||a.find("type=\"text\"")!=string::npos
        ||a.find("type=\"search\"")!=string::npos
        ||a.find("type=search")!=string::npos
        ||a.find("submit")!=string::npos
        ||a.find("<button")!=string::npos;
    if(b.empty()||a!=b)
        return string("ok:応答が語で変わる (")
            +std::to_string(a.size())+" vs "+std::to_string(b.size())+")"
            +(form?",フォームあり":",フォーム要素は見つからず(API型)");
    return form?"no:フォームはあるが応答が語によらず同じ"
               :"no:応答が語によらず同じ";
}

// ページ内の JS 検索の手がかり (api / search を含む URL) を**記録だけ**する。
// 中身は取らない。js_search.tsv: 出元 \t 手がかり
static void js_search_clues(const string& page,const string& src){
    std::lock_guard<std::mutex> lk(io_mu);   // 並列の語から同時に書かれる
    FILE* f=fopen("js_search.tsv","ab");
    if(!f) return;
    size_t sp=0;
    for(int n=0;n<5;n++){
        size_t p=page.find("api",sp);
        if(p==string::npos) break;
        size_t e=page.find('"',p); if(e==string::npos||e-p>200) { sp=p+3; continue; }
        size_t b=page.rfind('"',p);
        if(b!=string::npos&&b+1<p){
            string u=page.substr(b+1,e-b-1);
            if(u.size()<200&&u.size()>4){
                std::fprintf(f,"%s\t%s\n",src.c_str(),u.c_str()); n++; }
        }
        sp=e;
    }
    fclose(f);
}

// 検索源の一覧を読み、判定のない行を試して TSV を更新する (--probe で再試行)
// 語を URL の q= に当てるときのパーセントエンコード
static string curl_escape(const string& s){
    string o; char buf[8];
    for(unsigned char c:s){
        if((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')
           ||c=='-'||c=='_'||c=='.'||c=='~') o+=(char)c;
        else { std::snprintf(buf,sizeof(buf),"%%%02X",c); o+=buf; }
    }
    return o;
}
// uddg= に入った結果 URL の復元
static string url_unescape(const string& s){
    string o;
    for(size_t i=0;i<s.size();i++){
        if(s[i]=='%'&&i+2<s.size()){
            auto hx=[](char c)->int{
                if(c>='0'&&c<='9') return c-'0';
                if(c>='a'&&c<='f') return c-'a'+10;
                if(c>='A'&&c<='F') return c-'A'+10;
                return -1; };
            int h=hx(s[i+1]),l=hx(s[i+2]);
            if(h>=0&&l>=0){ o+=(char)((h<<4)|l); i+=2; continue; }
        }
        if(s[i]=='+') o+=' ';
        else o+=s[i];
    }
    return o;
}

static vector<SearchSite> load_sites(bool reprobe){
    vector<SearchSite> sites;
    if(FILE* f=fopen("search_sites.tsv","rb")){
        char line[4096];
        while(fgets(line,sizeof(line),f)){
            string l(line);
            while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
            if(l.empty()) continue;
            size_t t1=l.find('\t'); if(t1==string::npos) continue;
            SearchSite s; s.name=l.substr(0,t1);
            size_t t2=l.find('\t',t1+1);
            s.tmpl=(t2==string::npos)?l.substr(t1+1):l.substr(t1+1,t2-t1-1);
            s.verdict=(t2==string::npos)?"":l.substr(t2+1);
            sites.push_back(s);
        }
        fclose(f);
    }
    if(sites.empty()){   // 既定の 3 源 (データとして残るので消せる)
        sites.push_back({"wikipedia","ja.wikipedia.org/w/api.php?action=opensearch&search=%s&limit=5&format=json",""});
        sites.push_back({"ddg","html.duckduckgo.com/html/?q=%s",""});
        sites.push_back({"bing","www.bing.com/search?format=rss&q=%s",""});
    }
    bool ch=false;
    for(auto& s:sites){
        if(reprobe||s.verdict.empty()){
            // opensearch API 型は語を打ち込むフォームの判定と別軸なので
            // probe せず ok とする (応答は常に JSON で形が同じになる)
            if(!reprobe&&s.tmpl.find("opensearch")!=string::npos)
                s.verdict="ok:opensearch API";
            else s.verdict=probe_search(s);
            ch=true;
            std::printf("[検索源] %s → %s\n",s.name.c_str(),s.verdict.c_str());
        }
    }
    if(ch){
        FILE* f=fopen("search_sites.tsv","wb");
        if(f){ for(const auto& s:sites)
            std::fprintf(f,"%s\t%s\t%s\n",
                s.name.c_str(),s.tmpl.c_str(),s.verdict.c_str());
            fclose(f); }
    }
    return sites;
}

// Wikipedia のエントリページ (シード) を OpenSearch API で引く。
// 検索エンジンではなく、語の前方一致で title を直接引く API。
// なぜ選ばれたかは why に残す (context.hex の選択理由ノードに入る)。
static string wiki_seed(const string& term,string* why){
    // 自前ブラウザ (browser.mm) で OpenSearch API を引く (curl はもう使わない)
    string raw=http_get("https://ja.wikipedia.org/w/api.php"
        "?action=opensearch&limit=5&format=json&search="
        +curl_escape(term));
    // opensearch の応答: ["語",["t1","t2",...],[...],[...]]
    // 最初の文字列 (語のエコー) を読み飛ばし、次の配列 (title の並び) を素取り
    vector<string> titles;
    size_t p=raw.find("[\"");
    if(p!=string::npos){
        p+=1;
        // 1 個目の文字列を飛ばす
        if(p<raw.size()&&raw[p]=='"'){
            size_t e=p+1;
            while(e<raw.size()){
                if(raw[e]=='\\'){ e+=2; continue; }
                if(raw[e]=='"') break;
                e++;
            }
            p=e+1;                               // 直後は ,  [ のはず
        }
        while(p<raw.size()&&raw[p]!=',') p++;    // 第 1 要素の残りをスキップ
        while(p<raw.size()&&raw[p]!='[') p++;    // title 配列の開始 [
        p++;
        while(p<raw.size()&&titles.size()<6){
            while(p<raw.size()&&(raw[p]==' '||raw[p]==',')) p++;
            if(p>=raw.size()||raw[p]==']') break;
            if(raw[p]!='"') break;
            size_t e=p+1;
            while(e<raw.size()){
                if(raw[e]=='\\'){ e+=2; continue; }
                if(raw[e]=='"') break;
                e++;
            }
            titles.push_back(json_unescape(raw.substr(p+1,e-p-1)));
            p=e+1;
        }
    }
    if(titles.empty()){ if(why) *why="opensearch:候補0件"; return ""; }
    // 語と共通文字が最も多い候補。語そのものと一致する候補は最優先
    string best; int bestscore=-1;
    for(const auto& t:titles){
        int sc=0;
        for(size_t i=0;i<term.size();){
            unsigned char c=(unsigned char)term[i];
            int len=(c<0x80)?1:((c&0xE0)==0xC0?2:((c&0xF0)==0xE0?3:4));
            if(t.find(term.substr(i,(size_t)len))!=string::npos) sc++;
            i+=(size_t)len;
        }
        if(t==term) sc+=100;
        if(sc>bestscore){ bestscore=sc; best=t; }
    }
    if(best.empty()){ if(why) *why="opensearch:候補0件"; return ""; }
    if(why) *why="opensearch:title="+best+",共通文字="+std::to_string(bestscore);
    return "https://ja.wikipedia.org/wiki/"+best;
}

// 第 2 検索源: DuckDuckGo html 版。Wikipedia の候補が 0 件・失敗のときだけ
// 使う (検索元を 1 つに依存しないため)。結果の URL を 1 つ取り、シードにする。
// 取るのは**一般検索で見つかる公開ページの URL だけ** (robots 配慮は crawl 側)。
// URL のパーセントエンコード (語を q= に当てる) と復元
// ---- ミニ検索エンジンの 1 体 (語ごとに作る) ----
struct Page {
    string url, title, text;
    std::map<string,int> tf;
    int inbound=0;
    vector<string> chains;   // 文ごとの鎖 (読む前の単語化。読むのは鎖で)
};

// frontier_back (クロール候補の追加) の前方宣言
static void frontier_back(vector<string>& frontier,vector<Page>& pages,const string& l);
// 残りの場所の保存 (frontier.tsv) とサイトタグ (site_tags.tsv) の前方宣言
static vector<string> frontier_urls(const char* state);
static void frontier_log(const string& url,const char* state,const string& term);
static string site_host(const string& url);
static std::map<string,std::set<string>> load_site_tags();
static int tag_overlap(const std::map<string,std::set<string>>& tags,
                       const string& host,const std::map<string,int>& qtf);
// クロール: シードから深さ 1、最大 6 ページ。転置索引 (pages[].tf) と
// リンク数 (inbound) を作る。Google の 1〜2 段に相当する部分。
// frontier_back: 候補を 1 つ後ろに足す。既に走査したページへのリンクは
// 被リンク (inbound) として数え、重複は足さない。
static void frontier_back(vector<string>& frontier,vector<Page>& pages,const string& l){
    for(auto& pg:pages) if(pg.url==l){ pg.inbound++; return; }
    for(const auto& l2:frontier) if(l2==l) return;
    if(frontier.size()+pages.size()<6) frontier.push_back(l);
}

// sitemap の <loc> を素取りする (sitemap.xml / サイトマップ索引の両方)。
// リンクで辿れない「島」のページは sitemap に自分で列挙されている —
// これが Google 等の先行例 (sitemaps.org プロトコル) での島の見つけ方。
static vector<string> sitemap_locs(const string& xml){
    vector<string> out;
    size_t p=0;
    while((p=xml.find("<loc>",p))!=string::npos){
        p+=5;
        size_t e=xml.find("</loc>",p);
        if(e==string::npos) break;
        string u=xml.substr(p,e-p);
        p=e;
        if(u.compare(0,4,"http")==0) out.push_back(u);
        if(out.size()>=12) break;
    }
    return out;
}

// 島対策: robots.txt の Sitemap: 行からサイトマップを取り、同じホストの
// URL をクロール候補に足す。サイトマップ索引 (<sitemapindex>) なら
// 子サイトマップを 1 段だけ展開する。上限は小さく保つ (robots 配慮)。
static void add_sitemap_urls(const string& seed_url,vector<string>& frontier,
                             const vector<Page>& pages){
    string host=seed_url.substr(0,seed_url.find('/',8));
    string robots=http_get(host+"/robots.txt");
    int added=0;
    size_t sp=0;
    while(added<5&&(sp=robots.find("Sitemap:",sp))!=string::npos){
        sp+=8;
        while(sp<robots.size()&&robots[sp]==' ') sp++;
        size_t e=robots.find('\n',sp); if(e==string::npos) e=robots.size();
        string sm=robots.substr(sp,e-sp);
        while(!sm.empty()&&(sm.back()=='\r'||sm.back()==' ')) sm.pop_back();
        if(sm.empty()) continue;
        string xml=http_get(sm);
        if(xml.find("<sitemapindex")!=string::npos){
            // 索引: 子サイトマップの 1 つ目だけ展開する
            vector<string> subs=sitemap_locs(xml);
            if(subs.empty()) continue;
            xml=http_get(subs.front());
        }
        for(const auto& u:sitemap_locs(xml)){
            if(added>=5) break;
            if(u==seed_url) continue;
            if(u.rfind(host,0)!=0) continue;      // 同じホストだけ
            bool dup=false;
            for(const auto& f:frontier) if(f==u){ dup=true; break; }
            for(const auto& pg:pages) if(pg.url==u){ dup=true; break; }
            if(!dup){ frontier.push_back(u); added++; }
        }
    }
}

// 複数ページの仕上げ (クロールが終わってから 1 回だけ):
//   1. 同一内容のページ (URL の表記だけ違う: %-エンコードとデコード済み等)
//      は 1 つに寄せる。これをしないと次の共通行判定で本文まで消える
//   2. 複数ページに共通して現れる行は nav / boilerplate (サイト共通
//      部品) なので捨てる。本文だけが残る (ページ固有の行だけを数える)
static void finish_pages(vector<Page>& pages){
    {
        vector<Page> uniq;
        for(const auto& pg:pages){
            bool dup=false;
            for(const auto& u:uniq) if(u.text==pg.text){ dup=true; break; }
            if(!dup) uniq.push_back(pg);
        }
        pages=uniq;
    }
    std::map<string,int> lineseen;
    for(auto& pg:pages){
        // **読む前の単語化**: 本文の行 (文) を == 鎖に落としておく。
        // 読む側は鎖同士を比べるだけで、全文を理解して待たない。
        // 対偶 (同じ語の X と notX) が鎖の中で出た文だけ、後で ちゃんと読む
        {
            vector<string> chains; vector<string> deep;
            size_t p=0;
            while(p<pg.text.size()){
                size_t e=pg.text.find('\n',p); if(e==string::npos) e=pg.text.size();
                string l=pg.text.substr(p,e-p); p=e+1;
                if(l.empty()) continue;
                string c=chain_of(l);
                if(c.empty()) continue;
                chains.push_back(c);
            }
            string contra=chain_contrapositive(chains);
            if(!contra.empty())
                log_fact("webfetch","対偶",
                    pg.url+" の鎖に同じ語の両面 (対偶: "+contra+") が出た。"
                    "鎖だけでは決められないのでこのページだけ ちゃんと読む");
            pg.chains=chains;
        }
        std::set<string> per;
        size_t p=0;
        while(p<pg.text.size()){
            size_t e=pg.text.find('\n',p); if(e==string::npos) e=pg.text.size();
            string l=pg.text.substr(p,e-p); p=e+1;
            if(!l.empty()&&per.insert(l).second) lineseen[l]++;
        }
    }
    for(auto& pg:pages){
        string kept;
        size_t p=0;
        while(p<pg.text.size()){
            size_t e=pg.text.find('\n',p); if(e==string::npos) e=pg.text.size();
            string l=pg.text.substr(p,e-p); p=e+1;
            if(lineseen[l]>=2) continue;
            kept+=l+"\n";
        }
        pg.text=kept;
        pg.tf=tokenize(pg.text);
    }
}

// クロール: シードから深さ 1、最大 6 ページ。転置索引 (pages[].tf) と
// リンク数 (inbound) を作る。Google の 1〜2 段に相当する部分。
// **いいところだけ読む**: まずシード 1 枚だけ取って語が本文に載っていたら
// そこで打ち切り — sitemap 取りも残りのページも一切
// やらない。載らなかったときだけ島対策を始め、語の載るページに当たった
// 段階で残りは取らない (取ったぶんで順位づけする)。
static vector<Page> crawl(const string& seed,const string& term,
                          const std::set<string>& read_urls,bool scan,
                          string seed_html="",size_t max_pages=6,bool refresh=false){
    vector<Page> pages;
    std::set<string> seen=refresh?std::set<string>():read_urls;
    vector<string> frontier={seed};
    if(!refresh){
        // 前回打ち切った残りから読み進める (古いものが先)
        for(const auto& u:frontier_urls("残")) frontier_back(frontier,pages,u);
        // 対偶の深読みが残っているページを先に読み直す。
        for(const auto& u:frontier_urls("深")) frontier_back(frontier,pages,u);
    }
    // sitemap 取得は**後回し**: シードに語が載らなかった
    // ときだけ 1 回やる (島対策の通信は 3 通り以上あるので、不要ならゼロが速い)
    bool probed=false;
    auto probe=[&]{
        if(probed) return;
        probed=true;
        // 島対策 1: リンクで辿れないページも sitemap 経由で候補に足す
        add_sitemap_urls(seed,frontier,pages);
    };
    // 打ち切ったときの残りを hex で足して保存する (読み済みは除く)
    auto save_rest=[&]{
        for(const auto& u:frontier)
            if(!read_urls.count(u)) frontier_log(u,"残",term);
    };
    // **早い走査 (--scan)**: 島対策も残りのページも一切やらない (シード 1 枚)。
    // フロントエンド部品 (リンク抽出・JS 手がかり・redirects.tsv 記録) も
    // 飛ばす。文脈の理解は essay に任せ、ここは策定のための当たりだけ付ける
    while(!frontier.empty()&&pages.size()<(scan?1:max_pages)){
        // WebKit のメインイベントループを保つため、ページは直列に読む
        vector<string> batch;
        const size_t page_limit=scan?1:max_pages;
        const size_t batch_limit=(std::min)((size_t)4,page_limit-pages.size());
        while(batch.size()<batch_limit&&!frontier.empty()){
            string u=frontier.front(); frontier.erase(frontier.begin());
            if(seen.count(u)) continue;
            seen.insert(u);
            batch.push_back(u);
        }
        if(batch.empty()) continue;
        // 早い走査では軽い取得 (redirects.tsv への記録も飛ばす)。
        // シードの HTML を既に持っている (直打ちで取った) なら取得しない
        vector<string> htmls;
        if(!seed_html.empty()){
            htmls.assign(batch.size(),"");
            htmls[0]=seed_html;
            seed_html.clear();
        }else {
            htmls.reserve(batch.size());
            for(const auto& u:batch) htmls.push_back(scan?http_get(u):fetch_html_url(u));
        }
        for(size_t bi=0;bi<batch.size();bi++){
            const string& url=batch[bi];
            const string& html=htmls[bi];
            // 読んだことを 1 行足す (失敗も読んだ — 何度も取りに行かないため)
            if(!read_urls.count(url)) frontier_log(url,"読",term);
            if(html.size()<200) continue;
            Page pg; pg.url=url;
            pg.title=extract_page_title(html);
            pg.text=strip_boilerplate(html);
            if(pg.text.empty()) continue;
            pg.tf=tokenize(pg.text);
            // リンク: 1 ホップ先の候補 (上限 20)。**内部リンクを先に**並べ、
            // 外部リンクは内部が尽きたときの残り枠でたどる。ライセンス文書や
            // SNS への誘導リンクに流されないための順番づけ。
            vector<string> links=scan?vector<string>():extract_links(html,url);
            if(!scan) save_web_edges(url,links);
            if(!scan){
                // JS の非同期通信先は **記録だけ** (js_async.tsv)。中身を取りに行く
                // かどうかは別の判断として扱う (現時点では取らない)
                extract_async(html,url);
                // JS 検索の API 手がかりも **記録だけ** (js_search.tsv)
                js_search_clues(html,url);
            }
            string host=url.substr(0,url.find('/',8));
            vector<string> internal_links, external_links;
            for(const auto& l:links){
                if(l==url) continue;
                string path=l.rfind(host,0)==0?l.substr(host.size()):l;
                string low=path;
                std::transform(low.begin(),low.end(),low.begin(),[](unsigned char c){ return (char)std::tolower(c); });
                const bool resource=low.find(".json")!=string::npos||low.find(".xml")!=string::npos
                    ||low.find(".css")!=string::npos||low.find(".js")!=string::npos
                    ||low.find(".png")!=string::npos||low.find(".jpg")!=string::npos
                    ||low.find(".svg")!=string::npos||low.find(".ico")!=string::npos;
                if(resource) continue;
                if(l.rfind(host,0)==0) internal_links.push_back(l);
                else external_links.push_back(l);
            }
            auto article_first=[](const string& a,const string& b){
                auto score=[](const string& u){
                    int n=0;
                    if(u.find("/items/")!=string::npos||u.find("/entry-")!=string::npos
                       ||u.find("/posts/")!=string::npos||u.find("/article/")!=string::npos) n+=100;
                    if(u.find("urlscan.io/result/")!=string::npos) n+=300;
                    if(u.find("/tags/")!=string::npos) n+=25;
                    if(u.find("/search")!=string::npos) n+=20;
                    if(u.find("/login")!=string::npos||u.find("/signup")!=string::npos) n-=50;
                    return n;
                };
                return score(a)>score(b);
            };
            std::stable_sort(internal_links.begin(),internal_links.end(),article_first);
            std::stable_sort(external_links.begin(),external_links.end(),article_first);
            for(const auto& l:internal_links) frontier_back(frontier,pages,l);
            for(const auto& l:external_links) frontier_back(frontier,pages,l);
            // ヒット判定も鎖で: 検索語の鎖と文の鎖の重なり >= 4 で読めた
            // (対偶が出たページは ちゃんと読む = 例外なく本文判定も通す)
            bool hit=false;
            {
                string tc=chain_of(term);
                int need=tc.empty()?0:(std::min)(4,(int)chain_split(tc).size());
                int hits=0; string contra;
                for(const auto& c:pg.chains){
                    int ov=chain_overlap(tc,c);
                    if(ov>hits) hits=ov;
                }
                if(hits<need){
                    // 鎖で足りないとき、対偶があれば ちゃんと読む。ただし
                    // 同巡では読まない (予算を掛けない)。**深状態**で次の巡に
                    // 回す (frontier.tsv の状態=深。次の巡の最初に読み直す)
                    contra=chain_contrapositive(pg.chains);
                    if(contra.empty()) goto no_hit;
                    frontier_log(pg.url,"深",term);
                    log_fact("webfetch","対偶を次の巡に回す",
                        term+" の鎖では足りないが対偶 ("+contra+") が出た。"
                        "同巡では読まず、次の巡で全文を読み直す ("+pg.url+")");
                }
                hit=true;
                no_hit:;
            }
            pages.push_back(pg);
            // **いい所に当たった**: 語が本文に載るページを取ったら、残りの
            // ページは読まない (読ませない)。残りの場所は hex で足して保存し、
            // 次の巡 (別の語でも) そこから読み進める。シードで載ったときは
            // 島対策もやらない
            const bool urlscan_search_page=url.find("urlscan.io/search/")!=string::npos;
            if(hit&&!urlscan_search_page){ save_rest(); finish_pages(pages); return pages; }
        }
        probe();
    }
    save_rest();
    finish_pages(pages);
    return pages;
}

// ランキング: BM25 風。score = Σ (tf × IDF) + 2×被リンク + 5×サイトタグ。
// IDF = log(総ページ数 / df)。珍しい語でヒットするほど重い (IDF 大)。
// サイトタグ: そのホストが文脈を提供できた語 (site_tags.tsv) が、語と
// トークンで重なるほど盛る — 実績のあるサイトが勝つ。
static int rank_pages(const vector<Page>& pages,const string& term,
                      const std::map<string,std::set<string>>& tags,
                      const Page** best_out,string* why){
    auto qtf=tokenize(term);
    if(pages.empty()||qtf.empty()) return 0;
    int N=(int)pages.size();
    const Page* best=nullptr; double bestscore=-1;
    int hit_terms=0;
    for(const auto& kv:qtf){
        int df=0;
        for(const auto& pg:pages) if(pg.tf.count(kv.first)) df++;
        if(df==0) continue;
        hit_terms++;
        double idf=std::log((double)N/(double)df)+1.0;
        for(const auto& pg:pages){
            auto it=pg.tf.find(kv.first);
            if(it==pg.tf.end()) continue;
            double tf=(double)it->second;
            double score=std::min(tf*idf,40.0);          // 飽和 (BM25 の k1 風)
            score+=2.0*pg.inbound;                        // 被リンク (PageRank 代用)
            score+=5.0*tag_overlap(tags,site_host(pg.url),qtf);   // サイトの実績タグ
            if(score>bestscore){ bestscore=score; best=&pg; }
        }
    }
    if(best&&why){
        int inbound=best->inbound;
        int tg=tag_overlap(tags,site_host(best->url),qtf);
        *why="minigoogle:語ヒット="+std::to_string(hit_terms)+"/"
            +std::to_string((int)qtf.size())+",被リンク="+std::to_string(inbound)
            +",サイトタグ="+std::to_string(tg)
            +",走査="+std::to_string(N)+"ページ,score="+std::to_string((int)bestscore);
    }
    if(best) *best_out=best;
    return hit_terms;
}

static string rest_escape(const string& s){
    string out;
    for(char c:s){
        if(c=='\\') out+="\\\\";
        else if(c=='\n') out+="\\n";
        else if(c=='\r') continue;
        else if(c=='\t') out+="\\t";
        else out+=c;
    }
    return out;
}

static string page_record_path(const string& url,const string& title){
    uint64_t h=1469598103934665603ULL;
    const string key=url+"\n"+title;
    for(unsigned char c:key){ h^=c; h*=1099511628211ULL; }
    char name[64]; std::snprintf(name,sizeof(name),"page_records/page-%016llx.rest",
        (unsigned long long)h);
    return name;
}

// URL と結び付くタイトルごとに 1 ファイル。取得した本文を同じ OUT に置く。
static void write_page_record(const string& query,const Page& page){
    mkdir("page_records",0755);
    const string path=page_record_path(page.url,page.title);
    if(FILE* f=fopen(path.c_str(),"wb")){
        std::fprintf(f,"SEARCH %s\nGET %s\n###\nURL: %s\nTITLE: %s\nBODY:\n%s",
            rest_escape(query).c_str(),rest_escape(page.url).c_str(),
            rest_escape(page.url).c_str(),rest_escape(page.title).c_str(),page.text.c_str());
        fclose(f);
    }
}

struct RestHit { string url,title; int score=0,url_hits=0,title_hits=0; };

// .rest の各ページ記録を直接検索し、URL/title の対応を崩さず返す。
static int lookup_rest(const string& query){
    const auto qtf=tokenize(query);
    if(qtf.empty()){ std::printf("SEARCH %s\n###\nMATCHES 0\n",rest_escape(query).c_str()); return 1; }
    DIR* dir=opendir("page_records");
    if(!dir){ std::printf("SEARCH %s\n###\nMATCHES 0\n",rest_escape(query).c_str()); return 1; }
    vector<RestHit> ranked;
    struct dirent* ent;
    while((ent=readdir(dir))!=nullptr){
        string name=ent->d_name;
        if(name.size()<5||name.substr(name.size()-5)!=".rest") continue;
        std::ifstream in(string("page_records/")+name);
        if(!in) continue;
        RestHit hit; string line;
        while(std::getline(in,line)){
            if(line.rfind("URL: ",0)==0) hit.url=line.substr(5);
            else if(line.rfind("TITLE: ",0)==0) hit.title=line.substr(7);
        }
        if(hit.url.empty()) continue;
        const auto ut=tokenize(hit.url), tt=tokenize(hit.title);
        for(const auto& q:qtf){
            auto ui=ut.find(q.first);
            if(ui!=ut.end()){ hit.score+=8*ui->second*q.second; hit.url_hits++; }
            auto ti=tt.find(q.first);
            if(ti!=tt.end()){ hit.score+=12*ti->second*q.second; hit.title_hits++; }
        }
        if(hit.score>0) ranked.push_back(hit);
    }
    closedir(dir);
    std::stable_sort(ranked.begin(),ranked.end(),[](const RestHit& a,const RestHit& b){
        if(a.score!=b.score) return a.score>b.score;
        return a.url<b.url;
    });
    if(ranked.empty()){ std::printf("SEARCH %s\n###\nMATCHES 0\n",rest_escape(query).c_str()); return 1; }
    std::printf("SEARCH %s\n###\nMATCHES %d\n",rest_escape(query).c_str(),(int)ranked.size());
    for(const auto& hit:ranked)
        std::printf("GET %s\nTITLE %s\nSCORE %d\nURL_HITS %d\nTITLE_HITS %d\n###\n",
            rest_escape(hit.url).c_str(),rest_escape(hit.title).c_str(),hit.score,
            hit.url_hits,hit.title_hits);
    return 0;
}

// ---- 残りの場所の保存 (データで足す) ----
// frontier.tsv: 1 行 3 列: hex(url) \t 状態 \t 語
//   状態=読 : 読んだ。**どの語の検索でも 2 度読まない** (巡防止)
//   状態=残 : いい所に当たって打ち切ったとき、まだ読んでいない残り。
//             次の巡 (別の語でも) ここから読み進める
// URL は **hex で足す** (TAB・改行・空白を含む URL でも行が壊れない)
// hex は hexio.hpp (共通部品。ここ 1 か所だけ)
// 状態の行を 1 行足す (追加だけ。消さないので後から検査できる)
static void frontier_log(const string& url,const char* state,const string& term){
    std::lock_guard<std::mutex> lk(io_mu);
    if(FILE* f=fopen("frontier.tsv","ab")){
        std::fprintf(f,"%s\t%s\t%s\n",hex_encode(url).c_str(),state,term.c_str());
        fclose(f);
    }
}
// 状態の行を読む (状態で絞る)。hex の行は URL に戻す
static vector<string> frontier_urls(const char* state){
    vector<string> out;
    if(FILE* f=fopen("frontier.tsv","rb")){
        char line[8192];
        while(fgets(line,sizeof(line),f)){
            string l(line);
            while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
            size_t t1=l.find('\t'); if(t1==string::npos) continue;
            size_t t2=l.find('\t',t1+1);
            string st=(t2==string::npos)?l.substr(t1+1):l.substr(t1+1,t2-t1-1);
            if(st!=state) continue;
            string u=hex_decode(l.substr(0,t1));
            if(!u.empty()) out.push_back(u);
        }
        fclose(f);
    }
    return out;
}

static string fetch_html_url(const string& url){   // 通信先の記録つき
    return fetch_html(url,nullptr,nullptr);
}

// ---- 読むサイトのタグ (データで足す) ----
// site_tags.tsv: 1 行 3 列: ホスト \t タグ種 \t 値
//   タグ種=語 : そのサイトが文脈を提供できた語。**取れた実績がタグになる**
// 順位づけのとき、語のトークンとタグの語が重なるホストのページを盛る。
// 検索源をどこに依存するかをデータから決められる (タグが付いたサイトが
// 実際に効いていた証拠。行は追加だけ、消しても実行経路は残る)
static string site_host(const string& url){
    if(url.compare(0,4,"http")!=0) return "";
    return url.substr(0,url.find('/',8));
}
static std::map<string,std::set<string>> load_site_tags(){
    std::map<string,std::set<string>> out;
    if(FILE* f=fopen("site_tags.tsv","rb")){
        char line[8192];
        while(fgets(line,sizeof(line),f)){
            string l(line);
            while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
            size_t t1=l.find('\t'); if(t1==string::npos) continue;
            size_t t2=l.find('\t',t1+1); if(t2==string::npos) continue;
            size_t t3=l.find('\t',t2+1); if(t3==string::npos) continue;
            if(hex_maybe(l.substr(t2+1,t3-t2-1))!="語") continue;
            out[hex_maybe(l.substr(0,t1))].insert(hex_maybe(l.substr(t3+1)));
        }
        fclose(f);
    }
    return out;
}
// サイトに語のタグを 1 行足す (同じ (ホスト, 語) は 1 回だけ)
static void tag_site(std::map<string,std::set<string>>& tags,
                     const string& host,const string& term){
    std::lock_guard<std::mutex> lk(io_mu);
    if(host.empty()||term.empty()) return;
    auto& s=tags[host];
    if(!s.insert(term).second) return;
    if(FILE* f=fopen("site_tags.tsv","ab")){
        std::fprintf(f,"%s\t%s\t%s\n",hex_encode(host).c_str(),
            hex_encode("語").c_str(),hex_encode(term).c_str());
        fclose(f);
    }
}
// ホストのタグのうち、語とトークンが重なるものの数 (順位づけの盛り分け)
static int tag_overlap(const std::map<string,std::set<string>>& tags,
                       const string& host,const std::map<string,int>& qtf){
    auto it=tags.find(host);
    if(it==tags.end()) return 0;
    int n=0;
    for(const auto& t:it->second)
        for(const auto& kv:tokenize(t))
            if(qtf.count(kv.first)){ n++; break; }
    return n;
}

// ---- reference サイトのリスト (データで足す) ----
// reference_sites.tsv: 1 行 3 列: 名前 \t URLの形 (%s) \t タグ。
// コード用に適した reference をまとめたもの (REFERENCE.md が読み物)。
// 検索源に**追加で**入り、判定は ok 扱い (probe しない)。並列に走るので
// 追加しても遅くならない。取れたときはホストに reference タグも付ける。
static vector<SearchSite> load_reference_sites(
        std::map<string,string>* ref_tag_by_host){
    vector<SearchSite> out;
    if(FILE* f=fopen("reference_sites.tsv","rb")){
        char line[8192];
        while(fgets(line,sizeof(line),f)){
            string l(line);
            while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
            if(l.empty()||l[0]=='#') continue;
            size_t t1=l.find('\t'); if(t1==string::npos) continue;
            size_t t2=l.find('\t',t1+1); if(t2==string::npos) continue;
            SearchSite s;
            s.name=l.substr(0,t1);
            s.tmpl=l.substr(t1+1,t2-t1-1);
            s.verdict="ok:reference ("+l.substr(t2+1)+")";
            out.push_back(s);
            if(ref_tag_by_host){
                // site: フィルタで狙う**本文のホスト**をタグの相手にする
                // (検索は DDG 経路でも、クロールが辿り着く本文のホストには
                // そのドメインのタグしか付かないようにする)
                size_t sp=s.tmpl.find("site%3A");
                if(sp!=string::npos){
                    size_t b=sp+6,e=b;
                    while(e<s.tmpl.size()&&s.tmpl[e]!='%'&&s.tmpl[e]!='+') e++;
                    if(e>b) (*ref_tag_by_host)[s.tmpl.substr(b,e-b)]
                                =l.substr(t2+1);
                }else if(s.tmpl.find('?')==string::npos){
                    // 直打ちの公式 reference: テンプレートのホストをそのまま対応づける
                    size_t sl=s.tmpl.find('/');
                    string h=s.tmpl.substr(0,sl);
                    if(!h.empty()) (*ref_tag_by_host)[h]=l.substr(t2+1);
                }
            }
        }
        fclose(f);
    }
    return out;
}
// サイトに reference タグを 1 行足す (同じ (ホスト, タグ) は 1 回だけ)
static void tag_site_ref(const string& host,const string& tag){
    std::lock_guard<std::mutex> lk(io_mu);
    if(host.empty()||tag.empty()) return;
    // 読んで既に同じ行があれば足さない (行は追加だけ、消しても経路は残る)
    if(FILE* f=fopen("site_tags.tsv","rb")){
        char line[8192];
        bool have=false;
        while(fgets(line,sizeof(line),f)){
            string l(line);
            while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
            size_t t1=l.find('\t'); size_t t2=t1==string::npos?string::npos:l.find('\t',t1+1);
            if(t2==string::npos) continue;
            if(hex_maybe(l.substr(0,t1))==host
               &&hex_maybe(l.substr(t1+1,t2-t1-1))=="reference"
               &&hex_maybe(l.substr(t2+1))==tag){ have=true; break; }
        }
        fclose(f);
        if(have) return;
    }
    if(FILE* f=fopen("site_tags.tsv","ab")){
        std::fprintf(f,"%s\t%s\t%s\n",hex_encode(host).c_str(),
            hex_encode("reference").c_str(),hex_encode(tag).c_str());
        fclose(f);
    }
}

// ---- 鎖の永続化 (chains.tsv) と鎖へのタグ (chain_tags.tsv) ----
// chains.tsv: 1 行 3 列: hex(語) \t hex(鎖) \t hex(出典URL)
//   読む側 (essay/think) は全文でなくこの鎖を読む (読む前の単語化)
// chain_tags.tsv: 1 行 3 列: hex(鎖) \t hex(タグ種) \t hex(値)
//   タグ種=文 : 鎖の種類 (not を含む鎖は「否定」。対偶の深読み対象)
//   タグ種=語 : その鎖の文脈を提供できた語 (取れた実績がタグ。語タグは
//               文脈として採用したページの鎖にだけ付ける)
static void chains_log(const string& term,const vector<Page>& pages,
                       const string& best_url){
    std::lock_guard<std::mutex> lk(io_mu);
    FILE* cf=fopen("chains.tsv","ab");
    FILE* tf2=fopen("chain_tags.tsv","ab");
    FILE* kf=fopen("connections.tsv","ab");   // 意味のつながり (隣接語ペア)
    if(cf) for(const auto& pg:pages)
        for(const auto& c:pg.chains){
            std::fprintf(cf,"%s\t%s\t%s\n",hex_encode(term).c_str(),
                hex_encode(c).c_str(),hex_encode(pg.url).c_str());
            // 意味のつながり: 鎖の隣接語をペアで 1 行 (essay が全文を読まずに
            // この表から組む。テキトー読み込ませ — 速い方の道)
            if(kf){
                vector<string> toks=chain_split(c);
                for(size_t i=0;i+1<toks.size();i++)
                    std::fprintf(kf,"%s\t%s\t%s\n",hex_encode(toks[i]).c_str(),
                        hex_encode(toks[i+1]).c_str(),hex_encode(term).c_str());
            }
            if(tf2){
                const char* val=(c.find("not")!=string::npos)?"否定":"定義";
                std::fprintf(tf2,"%s\t%s\t%s\n",hex_encode(c).c_str(),
                    hex_encode("文").c_str(),hex_encode(string(val)).c_str());
                // 語タグ: 文脈として採用したページの鎖にだけ付ける
                if(pg.url==best_url)
                    std::fprintf(tf2,"%s\t%s\t%s\n",hex_encode(c).c_str(),
                        hex_encode("語").c_str(),hex_encode(term).c_str());
            }
        }
    if(cf) fclose(cf);
    if(tf2) fclose(tf2);
    if(kf) fclose(kf);
}

struct FetchFragment { string context, source, reason; };

int main(int argc,char** argv){
    // 動画/Web scrape は neodax の web 分類へ委譲する。従来の
    // SEARCH/GET の queries.rest 経路は下の本体をそのまま使う。
    bool video_mode=false,web_mode=false,url_mode=false;
    for(int i=1;i<argc;i++){
        const string arg=argv[i];
        if(arg=="--video") video_mode=true;
        else if(arg=="--web-scrape") web_mode=true;
        else if(arg=="--url") url_mode=true;
    }
    if(video_mode||web_mode||url_mode){
        std::vector<char*> native_args;
        native_args.push_back(argv[0]);
        native_args.push_back(const_cast<char*>(video_mode?"video":"web-scrape"));
        for(int i=1;i<argc;i++){
            const string arg=argv[i];
            if(arg=="--video"||arg=="--web-scrape") continue;
            native_args.push_back(argv[i]);
        }
        const int native_argc=static_cast<int>(native_args.size());
        return video_mode ? nx_video_scrape_command(native_argc,native_args.data(),stdout)
                          : nx_web_scrape_command(native_argc,native_args.data(),stdout);
    }

    // --scan: 早い走査 (シード 1 枚だけ。フロントエンド部品をスキップする)
    bool scan=false;
    string lookup_query;
    for(int i=1;i<argc;i++){
        if(std::string(argv[i])=="--scan") scan=true;
        else if(std::string(argv[i])=="--lookup"&&i+1<argc) lookup_query=argv[++i];
    }
    if(!lookup_query.empty()) return lookup_rest(lookup_query);
    // queries.rest: SEARCH <語>、任意で GET <URL>、### で 1 件を閉じる。
    // 旧 queries.tsv は読み取り互換だけを残す。
    vector<std::pair<string,string>> queries;
    bool rest_queue=false;
    { const auto entries=query_rest_read();
      if(!entries.empty()){
          rest_queue=true;
          for(const auto& q:entries) queries.push_back({q.term,q.url});
      }else if(FILE* f=fopen("queries.rest","rb")){
          rest_queue=true; fclose(f);
      }
    }
    if(!rest_queue){
        if(FILE* f=fopen("queries.tsv","rb")){
            char line[4096];
            while(fgets(line,sizeof(line),f)){
                string l(line); while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
                if(l.empty()) continue;
                size_t t=l.find('\t');
                if(t==string::npos) queries.push_back({hex_maybe(l),""});
                else queries.push_back({hex_maybe(l.substr(0,t)),hex_maybe(l.substr(t+1))});
            }
            fclose(f);
        }else { std::printf("queries.rest がない (SEARCH <語> と ### を書いてください)\n"); return 1; }
    }
    if(queries.empty()){ std::printf("queries.rest が空\n"); return 1; }

    // then/now: context.hex に同じ語のノードがあれば再取得しない
    vector<string> have;
    { FILE* f=fopen("context.hex","rb");
      if(f){ char line[131072];
          while(fgets(line,sizeof(line),f)){
              string l(line); string term,url,title,body,reason;
              if(context_hex_read(l,term,url,title,body,reason)) have.push_back(term);
          } fclose(f); } }
    auto already=[&](const string& term){
        for(const auto& h:have) if(h==term) return true; return false; };

    // 読み済みの URL (どの語でも 2 度読まない — 巡防止) と、読んだサイトの
    // タグ (取れた実績。順位づけの盛り分けに効く) は 1 度だけ読む
    std::set<string> read_urls;
    { vector<string> r=frontier_urls("読");
      read_urls.insert(r.begin(),r.end()); }
    std::map<string,std::set<string>> site_tags=load_site_tags();
    // reference サイト (reference_sites.tsv) は検索源に追加で入る
    std::map<string,string> ref_tag_by_host;

    auto write_pages=[&](const string& query,const vector<Page>& pages){
        std::lock_guard<std::mutex> lk(io_mu);
        for(const auto& pg:pages) write_page_record(query,pg);
    };

    FILE* of=fopen("context.hex","ab");
    if(!of){ std::printf("context.hex を開けない\n"); return 1; }
    int got=0,miss=0;
    std::vector<bool> pending(queries.size(),false);
    // 旧 2 秒予算の 3 倍 (6 秒)。語を処理し切れない場合は queries.rest に残す。
    // (アルゴリズムの策定は
    // 早く、文脈の理解=深読みは時間が掛かってもよい — 策定に使う分だけ取る)。
    // 予算を超えたら残りの語は queries.rest に残す (次の巡に回る)。
    // loop (駆動器) が残り予算を環境変数で渡す (killtime の掛け算を防ぐ)
    long budget_ms=6000;
    if(const char* b=std::getenv("WEBFETCH_BUDGET_MS")){
        long v=atol(b); if(v>0) budget_ms=v;
    }
    auto run_t0=std::chrono::steady_clock::now();
    auto budget_over=[&]{
        return std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now()-run_t0).count()>=budget_ms; };
    // 検索源の一覧は 1 回だけ読む (語ごとに読み直さない)
    // 検索源の一覧は語ループの前 1 回だけ (並列に読ませない)
    vector<SearchSite> sites=load_sites(false);
    { for(auto& r:load_reference_sites(&ref_tag_by_host)) sites.push_back(r); }
    // 失敗しても取得済みの断片を残す (failed.tsv: 語・断片・出典・理由を hex で)。
    auto record_failure=[&](const string& term,const string& partial,
                            const string& source,const string& reason){
        std::lock_guard<std::mutex> lk(io_mu);
        FILE* f=fopen("failed.tsv","ab");
        if(!f) return;
        string clip=partial.size()>4000?partial.substr(0,4000):partial;
        std::fprintf(f,"%s\t%s\t%s\t%s\n",hex_encode(term).c_str(),
            hex_encode(clip).c_str(),hex_encode(source).c_str(),hex_encode(reason).c_str());
        fclose(f);
    };
    auto record_fragments=[&](const string& term,const string& ctx,
                              const string& src,const string& why,
                              const vector<FetchFragment>& fragments){
        if(fragments.empty()){ record_failure(term,ctx,src,why); return; }
        for(const auto& f:fragments)
            record_failure(term,f.context,f.source,f.reason);
    };
    auto process_word=[&](const std::pair<string,string>& q)->char{
      // 戻り値: 0=文脈を追加, 1=失敗, 2=既存で飛ばす
      {
        if(already(q.first)){ std::printf("[既存] %s\n",q.first.c_str()); return 2; }

        // 語ごとの所要 (検索/取得を合算して 1 行で出す)
        auto q_t0=std::chrono::steady_clock::now();

        string ctx, src, why, title;
        vector<FetchFragment> fragments;
        long search_ms=0,crawl_ms=0;   // 段ごとの所要 (検索段・取得段)
        if(!q.second.empty()){
            // 直接 URL が最優先 (queries.rest の GET 行)。
            string html=fetch_html(q.second,nullptr,nullptr);
            title=extract_page_title(html);
            ctx=strip_boilerplate(html);
            src=q.second; why="direct:url";
            if(!ctx.empty()){
                Page page; page.url=src; page.title=title; page.text=ctx;
                write_pages(q.first,vector<Page>{page});
            }
        }else{
            // 検索源は search_sites.tsv の判定 ok の行を順に試す。
            // 1 元が壊れても次の元で取れる (多源化)。一覧は 1 度だけ読む。
            bool got_ctx=false;
            int subst=0;
            // 語が本文にない最良候補は予備として取っておく (全源が
            // 外れたときの落ち場)。ビットマップ画像のような**関連ページ**
            // は派生語ではないので、まずは語の載る文脈を優先する。
            string fb_ctx,fb_src,fb_why; int fb_subst=0;
            // 自前検索: Qiita/Ameba (または crawl_seeds.tsv) の検索欄を
            // JSで見つけて送信し、結果ページの a href を辿って候補を選ぶ。
            auto own_t0=std::chrono::steady_clock::now();
            vector<Page> own_pages;
            auto own_has_candidate=[&]{
                const Page* candidate=nullptr; string candidate_why; int candidate_subst=0;
                return rank_pages(own_pages,q.first,site_tags,&candidate,&candidate_why)>0
                    &&candidate&&context_ok(candidate->text,&candidate_subst);
            };
            bool own_found=false;
            for(const auto& seed_template:load_crawl_seeds()){
                const string seed=seed_template.find("%s")==string::npos
                    ?seed_template:site_url(seed_template,curl_escape(q.first));
                string search_term=q.first;
                if(seed.find("urlscan.io")!=string::npos&&search_term.find('.')!=string::npos
                   &&search_term.find(' ')==string::npos&&search_term.find(':')==string::npos)
                    search_term="domain:"+search_term;
                string result_url;
                string result_html=browser_search(seed,search_term,&result_url);
                if(result_url.empty()) result_url=seed;
                vector<Page> part=crawl(result_url,q.first,read_urls,false,result_html,2,true);
                own_pages.insert(own_pages.end(),part.begin(),part.end());
                if(own_has_candidate()) break;
                if(result_url==seed){
                    int tried=0;
                    const auto portals=discover_search_urls(result_html,seed);
                    std::printf("[検索入口探索] %s: %zu候補\n",seed.c_str(),portals.size());
                    for(const auto& portal:portals){
                        if(portal==seed||tried++>=2) continue;
                        std::printf("[検索入口試行] %s\n",portal.c_str());
                        string found_url; string found_html=browser_search(portal,q.first,&found_url);
                        if(found_url.empty()) found_url=portal;
                        vector<Page> found=crawl(found_url,q.first,read_urls,false,found_html,2,true);
                        own_pages.insert(own_pages.end(),found.begin(),found.end());
                        if(own_has_candidate()){ own_found=true; break; }
                    }
                }
                if(own_found) break;
            }
            const Page* own_best=nullptr; string own_why;
            int own_hits=rank_pages(own_pages,q.first,site_tags,&own_best,&own_why);
            write_pages(q.first,own_pages);
            if(own_best&&own_hits>0&&context_ok(own_best->text,&subst)){
                ctx=own_best->text; src=own_best->url; title=own_best->title;
                why="自前リンク検索:"+own_why; got_ctx=true;
                std::printf("[自前検索] %s (%dページ, %s)\n",
                    q.first.c_str(),(int)own_pages.size(),src.c_str());
            }
            crawl_ms+=(long)std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now()-own_t0).count();
            // 判定 ok の検索エンジン型の結果ページを順に読み、後で順位を試す。
            // opensearch API 型は seed 引きが 1 回なのでそのまま直列でよい。
            std::map<string,string> rh_by_site;
            auto t_search0=std::chrono::steady_clock::now();
            // 1 つの検索源を試す (取れたら true)。共通の本体はここ 1 か所
            auto try_site=[&](const SearchSite& s)->bool{
                why=s.name+":"+s.verdict;
                string seed, seed_html;   // seed_html: 直打ちで既に取った HTML
                if(s.tmpl.find('?')==string::npos){
                    // 公式 reference の直打ち (検索を挟まない別の方法)。
                    // 例: https://cppreference.com/cpp/container/<語>
                    seed="https://"+site_url(s.tmpl,curl_escape(q.first));
                    seed_html=http_get(seed);
                    why=s.name+":直打ち="+seed;
                }else if(s.tmpl.find("opensearch")!=string::npos){
                    // **本文 URL 直打ちを先に**: 語がそのまま記事名なら
                    // 1 通信で済む (opensearch 引き → 記事取得の 2 通信を 1 に)。
                    // 直打ちの HTML に語が載っていたらその HTML を使う
                    string direct="https://ja.wikipedia.org/wiki/";
                    for(unsigned char c:q.first)
                        direct+=(c==' ')?'_':(char)c;
                    string dh=http_get(direct);
                    if(dh.size()>20000&&dh.find(q.first)!=string::npos){
                        seed=direct; seed_html=dh;
                        why=s.name+":直打ち="+direct;
                    }else{
                        seed=wiki_seed(q.first,&why);
                    }
                }else{
                    // 検索エンジン型: (先に取得した) 結果ページから、
                    // 検索サイト自身ではない結果リンクを 1 つシードにする
                    string rurl="https://"+site_url(s.tmpl,curl_escape(q.first));
                    string rh=rh_by_site[s.name];
                    js_search_clues(rh,rurl);
                    // RSS 検索結果 (format=rss): bot 判定の html ページより
                    // 確実で、行指向データそのもの。<item><link> を素取りする
                    if(rh.compare(0,5,"<?xml")==0 && rh.find("<item>")!=string::npos){
                        size_t p=0;
                        while((p=rh.find("<link>",p))!=string::npos){
                            p+=6;
                            size_t e=rh.find("</link>",p); if(e==string::npos) break;
                            string t=rh.substr(p,e-p); p=e;
                            if(t.compare(0,4,"http")!=0) continue;
                            size_t co=t.find(":80/"); if(co!=string::npos) t=t.substr(0,co)+t.substr(co+3);
                            // 検索サイト自身のリンク (channel/image) は飛ばす
                            if(t.find("bing.com")!=string::npos) continue;
                            if(t.find(s.name)!=string::npos) continue;
                            seed=t; why=s.name+":rss="+t; break;
                        }
                    } else if(rh.size()>500){
                        string host=rurl.substr(0,rurl.find('/',8));
                        // 1 巡目: リダイレクタ (uddg=) の結果リンクを優先。
                        // 2 巡目: 検索サイト自身でない最初の http リンク。
                        for(int pass=0;pass<2&&seed.empty();pass++){
                            for(const auto& u:extract_links(rh)){
                                string t=u;
                                size_t uddg=t.find("uddg=");
                                if(uddg!=string::npos){
                                    t=t.substr(uddg+5);
                                    size_t amp=t.find('&');
                                    if(amp!=string::npos) t=t.substr(0,amp);
                                    t=url_unescape(t);
                                } else if(pass==0) continue;   // 1 巡目はリダイレクタだけ
                                if(t.compare(0,2,"//")==0) t="https:"+t;
                                if(t.compare(0,4,"http")!=0) continue;
                                // 検索サイト自身 (そのサブドメイン含む) は nav なので除く
                                if(t.find("duckduckgo.com")!=string::npos) continue;
                                if(t.compare(0,host.size(),host)==0) continue;
                                seed=t; why=s.name+":link="+t; break;
                            }
                        }
                    }
                }
                if(seed.empty()) return false;
                search_ms+=(long)std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now()-t_search0).count();
                t_search0=std::chrono::steady_clock::now();
                vector<Page> pages=crawl(seed,q.first,read_urls,scan,seed_html); seed_html.clear();
                crawl_ms+=(long)std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now()-t_search0).count();
                t_search0=std::chrono::steady_clock::now();
                write_pages(q.first,pages);
                const Page* best=nullptr;
                const std::map<string,std::set<string>> site_snap=[&]{
                    std::lock_guard<std::mutex> lk(io_mu); return site_tags; }();
                int hits=rank_pages(pages,q.first,site_snap,&best,&why);
                // 鎖を chains.tsv に落とし、採用ページの鎖に語のタグを付ける
                chains_log(q.first,pages,best?best->url:string());
                // 出典ごとの本文断片を全部残す (後で同じ語に grouped する)。
                {
                    const Page* fragment=best;
                    if(!fragment) for(const auto& pg:pages)
                        if(!pg.text.empty()){ fragment=&pg; break; }
                    if(fragment&&!fragment->text.empty())
                        fragments.push_back({fragment->text,fragment->url,
                            s.name+":"+why+" (取得済みの断片)"});
                }
                if(!best||hits==0){ why=s.name+":"+why; return false; }
                ctx=best->text; src=best->url; title=best->title;
                if(context_ok(ctx,&subst)){
                    if(ctx.find(q.first)!=string::npos) return true;
                    if(fb_ctx.empty()){ fb_ctx=ctx; fb_src=src;
                        fb_why=s.name+":"+why+" (語は本文になし)";
                        fb_subst=subst;
                        log_fact("webfetch","語が本文になし",
                            q.first+" を "+s.name+" で探したが語は載らなかった ("+why+")");
                    }
                }
                why=s.name+":語が本文にない";
                ctx.clear();
                return false;
            };
            // **まず opensearch (シード 1 回で済む源) だけ試す** — これで語の
            // 載る文脈が取れれば、他の検索源の結果ページは一切取らない
            // (1 語あたりの通信を 2 枚に抑える。アルゴリズムの策定は早く)
            if(!got_ctx) for(const auto& s:sites){
                if(s.verdict.compare(0,2,"ok")!=0) continue;
                if(s.tmpl.find("opensearch")==string::npos) continue;
                if(try_site(s)){ got_ctx=true; break; }
            }
            // 取れなかったときだけ、別の方法に切り替える。
            // 1) 公式 reference の const (直打ち・忘れちゃダメ)
            // 2) 公式 reference の追加分 (直打ち・非 const)
            // 3) reference サイト (site: 検索)
            // 4) 一般の検索エンジン
            // 結果ページは先に直列取得し、サイトの優先順に試す。
            if(!got_ctx){
                vector<const SearchSite*> order;
                for(int pass=0;pass<4;pass++){
                    for(const auto& s:sites){
                        if(s.verdict.compare(0,2,"ok")!=0) continue;
                        if(s.tmpl.find("opensearch")!=string::npos) continue;
                        const bool direct=s.tmpl.find('?')==string::npos;
                        const bool ref=s.verdict.find("reference")!=string::npos;
                        const bool is_const=s.verdict.find("const")!=string::npos;
                        const int cls=direct?(is_const?0:1):(ref?2:3);
                        if(cls!=pass) continue;
                        order.push_back(&s);
                    }
                }
                vector<string> rurls,rnames;
                for(                const SearchSite* const s:order){
                    if(s->tmpl.find('?')==string::npos) continue;
                    rurls.push_back("https://"+site_url(s->tmpl,curl_escape(q.first)));
                    rnames.push_back(s->name);
                }
                vector<string> rhs; rhs.reserve(rurls.size());
                for(const auto& u:rurls) rhs.push_back(fetch_html_url(u));
                for(size_t i=0;i<rnames.size()&&i<rhs.size();i++)
                    rh_by_site[rnames[i]]=rhs[i];
                for(const SearchSite* s:order){
                    if(try_site(*s)){ got_ctx=true; break; }
                }
            }
            if(!got_ctx && !fb_ctx.empty()){
                // 全源が語の載るページを返さなかったときだけ、関連ページを
                // 関係を明示して渡す (無いよりは読み手の材料になる)
                ctx=fb_ctx; src=fb_src; why=fb_why; subst=fb_subst;
                got_ctx=true;
            }
            if(!got_ctx){
                record_fragments(q.first,ctx,src,why,fragments);
                std::printf("[取得できず] %s (%s)\n",
                    q.first.c_str(),why.c_str());
                log_fact("webfetch","取得できず",
                    q.first+" の情報がどの検索源でも手に入らなかった");
                return 1;
            }
        }

        // 実質のない文脈は書かない (ネット断でも従来動作を壊さない)
        int subst=0;
        if(!context_ok(ctx,&subst)){
            record_fragments(q.first,ctx,src,why,fragments);
            std::printf("[取得できず] %s (実質 %d 文字)\n",q.first.c_str(),subst);
            log_fact("webfetch","実質不足",
                q.first+" は取れたが中身が薄い (実質 "+jp_mo(subst)+")");
            return 1; }
        if(ctx.size()>60000) ctx.resize(60000);   // 文脈も 60KB に制限
        {   std::lock_guard<std::mutex> lk(io_mu);   // 並列の語が同じ context.hex に書く
            std::fprintf(of,"(%s (%s (%s) (%s)) (%s))\n",
                hex_encode(q.first).c_str(),hex_encode(src).c_str(),
                hex_encode(title).c_str(),hex_encode(ctx).c_str(),
                hex_encode(why).c_str());
        }
        // 取れた実績をサイトのタグとして 1 行足す (次の語の順位づけに効く)。
        // reference サイトの狙い先 (site: フィルタのドメイン) に届いた
        // ときだけ reference タグも 1 行足す
        tag_site(site_tags,site_host(src),q.first);
        {   string h=site_host(src);
            if(!h.empty()&&h.compare(0,8,"https://")==0) h=h.substr(8);
            auto rit=ref_tag_by_host.find(h);
            if(rit!=ref_tag_by_host.end()) tag_site_ref(rit->first,rit->second);
        }
        std::printf("[文脈] %s (%zu 文字, 実質 %d, 出典=%s)\n",
            q.first.c_str(),ctx.size(),subst,src.c_str());
        {
            long q_ms=(long)std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now()-q_t0).count();
            long local_ms=q_ms-search_ms-crawl_ms;   // 順位づけ・整形・書き込み
            std::printf("[時間] %s 計=%ldms (検索=%ld 取得=%ld 整形=%ld)\n",
                q.first.c_str(),q_ms,search_ms,crawl_ms,local_ms);
            log_fact("webfetch","調べる語の所要",
                q.first+" を調べるのに合計 "+jp_ms(q_ms)+"掛かった (検索 "
                +jp_ms(search_ms)+"、取得 "+jp_ms(crawl_ms)+"、整形 "
                +jp_ms(local_ms)+")");
        }
        }   /* 語の本体の括り */
        return 0;
    };
    // WKWebView はメインスレッド限定のため、語も直列に処理する。
    for(size_t wi=0;wi<queries.size();){
        if(budget_over()){
            std::printf("[時間切れ] 残り %zu 語は次の巡に回す\n",
                queries.size()-wi);
            for(size_t k=wi;k<queries.size();k++) pending[k]=true;
            log_fact("webfetch","時間切れ",
                "1 巡の時間予算 ("+jp_ms(budget_ms)+") を使い切ったので、残り "
                +jp_ken((long)(queries.size()-wi))+"は次の巡に回す");
            break;
        }
        const size_t n2=1;
        for(size_t k=0;k<n2;k++){
            const char r=process_word(queries[wi+k]);
            if(r==0) got++;
            else if(r==1){ miss++; pending[wi+k]=true; }
        }
        wi+=n2;
    }
    fclose(of);
    if(rest_queue||miss>0){
        std::vector<QueryRest> rest_pending;
        for(size_t i=0;i<queries.size();i++) if(pending[i])
            rest_pending.push_back({queries[i].first,queries[i].second});
        query_rest_write(rest_pending);
    }
    // 失敗語をそのまま捨てず、既存の essay 経路でローカルの材料から書く。
    // essay が無い・失敗したときは failed.tsv を残して次回に回す。
    bool have_failed=false;
    { FILE* ff=fopen("failed.tsv","rb"); if(ff){ have_failed=true; fclose(ff); } }
    if(have_failed){
        std::fflush(stdout);
        std::fflush(stderr);
        int frc=std::system("./essay --failed");
        if(frc!=0)
            log_fact("webfetch","失敗語のessay",
                "essay --failed が失敗した (failed.tsv は残す)");
        else
            log_fact("webfetch","失敗語のessay",
                "failed.tsv の語を essay.txt に書いた");
    }
    log_fact("webfetch","queries.rest を整理した",
        "queries.rest に残したのは "+jp_ken((long)miss)+"。文脈を追加できたのは "
        +jp_ken(got)+"、手に入らなかったのは "+jp_ken(miss)+"だった");
    std::printf("context.hex: %d 件追加, %d 件失敗 (page_records/*.rest に URL/title/body を保存)\n",got,miss);
    return 0;
}
