// webfetch.cpp — 「調べたい語 → 取得した文脈」をデータとして落とす取得器。
// **簡潔版**: kotoba の browser.mm には依存しない。取得は curl (popen)。
//
// 役割: queries.tsv (1 行 = 1 語, 任意で 2 列目に URL) を読み、
//   1. search_sites.tsv の検索 API (opensearch) で語からページを引く
//      (2 列目に URL があればそれを直接使う)
//   2. ページ本文を取って HTML を剥がし、語が多く出るページを選ぶ
//   3. context.tsv に 1 行 4 列で書く。**解釈はしない** (llm が読む)
//
// データの形 (1 行 4 列, TAB 区切り):
//   語 \t 出典URL \t 文脈 \t 選択理由
//   (文脈中の改行は "\n" という 2 文字にエスケープ)
//
// 使い方: make webfetch && ./webfetch   (queries.tsv を先に書く)
//   curl がない / ネットに繋がらないときは context.tsv を書かず
//   rc=1 で終わる。既存のファイルは壊さない。
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

using std::string;
using std::vector;

static int u8len(unsigned char c){
    return c<0x80?1:(c<0xE0?2:(c<0xF0?3:4));
}

static string tsv_escape(string s){
    string out;
    for(char c:s){
        if(c=='\\'){ out+="\\\\"; continue; }
        if(c=='\n'){ out+="\\n"; continue; }
        if(c=='\t'){ out+="\\t"; continue; }
        out+=c;
    }
    return out;
}

// ---- 取得: curl 1 枚 (システムの curl を popen で呼ぶ。依存はこれだけ) ----
static string http_get(const string& url){
    string cmd="curl -sL -m 20 -A 'Mozilla/5.0 (Macintosh) Chrome/124' '"
               +url+"'";
    FILE* f=popen(cmd.c_str(),"r");
    if(!f) return "";
    string out; char buf[8192]; size_t n;
    while((n=fread(buf,1,sizeof(buf),f))>0) out.append(buf,n);
    pclose(f);
    if(out.size()>300000) out.resize(300000);   // 1 ページ 300KB 打ち切り
    return out;
}

// ---- HTML を剥がす (script/style/nav は中身ごと捨てる) ----
static string strip_html(string h){
    string out; bool skip=false;
    for(size_t i=0;i<h.size();){
        if(h.compare(i,4,"<scr")==0||h.compare(i,4,"<sty")==0
           ||h.compare(i,5,"<nav ")==0||h.compare(i,5,"<nav>")==0
           ||h.compare(i,8,"<header ")==0||h.compare(i,8,"<header>")==0
           ||h.compare(i,8,"<footer ")==0||h.compare(i,8,"<footer>")==0){
            size_t n=i+1;
            while(n<h.size()&&isalnum((unsigned char)h[n])) n++;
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
            if(h.compare(i,6,"&#x27;")==0||h.compare(i,5,"&#39;")==0){ out+='\''; i+=6; continue; }
            out+=h[i];
        }
        i++;
    }
    return out;
}

// URL 中の語をエンコードする (空白と記号の最低限)
static string url_escape(const string& s){
    string out;
    for(char c:s){
        if(isalnum((unsigned char)c)||strchr("-_.~",(int)c)) out+=c;
        else { char b[8]; std::snprintf(b,sizeof(b),"%%%02X",(unsigned char)c); out+=b; }
    }
    return out;
}

// ---- 検索: opensearch API で語からページ URL を引く ----
// 応答: ["語",["t1",...],["url1",...],[...]] の url 配列を素直に抜く。
static vector<string> search_urls(const string& term){
    vector<string> out;
    string url="https://ja.wikipedia.org/w/api.php"
               "?action=opensearch&limit=3&format=json&search="
               +url_escape(term);
    string js=http_get(url);
    if(js.empty()) return out;
    // 3 番目の文字列配列が URL。先頭 2 つの配列 (語・見出し) を読み飛ばす
    size_t p=0; int arr=0;
    while(arr<3&&p<js.size()){
        size_t b=js.find('[',p);
        if(b==string::npos) break;
        size_t e=js.find(']',b);
        if(e==string::npos) break;
        if(++arr==3){
            size_t q=b;
            while((q=js.find('"',q))!=string::npos&&q<e){
                size_t s2=js.find('"',q+1);
                if(s2==string::npos||s2>e) break;
                out.push_back(js.substr(q+1,s2-q-1));
                q=s2+1;
            }
        }
        p=e+1;
    }
    return out;
}

// 語が本文に何回出たか (ASCII 語 + 日本語は部分一致)
static int hits(const string& body,const string& term){
    int n=0;
    bool ascii=(unsigned char)term[0]<0x80;
    if(ascii){
        for(size_t p=body.find(term);p!=string::npos;p=body.find(term,p+term.size())) n++;
        return n;
    }
    // 日本語: 2 字 (6 バイト) ごとの部分一致で数える
    for(size_t i=0;i+6<=term.size();i+=6){
        for(size_t p=body.find(term.substr(i,6));p!=string::npos;
            p=body.find(term.substr(i,6),p+6)) n++;
    }
    return n;
}

int main(){
    // queries.tsv: 1 行 = 1 語 (任意で 2 列目 = 直接使う URL)
    vector<std::pair<string,string>> queries;
    { FILE* f=fopen("queries.tsv","rb");
      if(!f){ std::fprintf(stderr,"webfetch: queries.tsv を開けない (1 行 1 語で書け)\n"); return 2; }
      char line[8192];
      while(fgets(line,sizeof(line),f)){
          size_t L=strlen(line); while(L&&(line[L-1]=='\n'||line[L-1]=='\r')) line[--L]=0;
          if(!L) continue;
          char* tab=(char*)memchr(line,'\t',L);
          queries.push_back(tab?std::make_pair(string(line,tab-line),string(tab+1))
                               :std::make_pair(string(line,L),string()));
      }
      fclose(f); }
    if(queries.empty()){ std::fprintf(stderr,"webfetch: queries.tsv が空\n"); return 2; }

    FILE* cf=fopen("context.tsv","wb");
    if(!cf){ std::fprintf(stderr,"webfetch: context.tsv を開けない\n"); return 2; }
    int got=0;
    for(const auto& q:queries){
        const string& term=q.first;
        // 候補 URL: 2 列目があればそれ 1 枚、なければ検索で最大 3 枚
        vector<string> urls;
        if(!q.second.empty()) urls.push_back(q.second);
        else urls=search_urls(term);
        // 語が最も多く出たページを文脈にする (選択理由に内訳を残す)
        string best_url,best_body; int best_h=0;
        string why;
        for(const string& u:urls){
            string body=strip_html(http_get(u));
            if(body.empty()) continue;
            int h=hits(body,term);
            if(h>best_h){ best_h=h; best_url=u; best_body=body; }
            why+=(why.empty()?"":" ")+u+"="+std::to_string(h);
        }
        if(best_h==0){
            std::fprintf(stderr,"webfetch: 語 [%s] の文脈が取れなかった\n",term.c_str());
            continue;
        }
        // 文脈: 語の最初の出現の前後 600 字
        size_t at=best_body.find(term);
        if(at==string::npos) at=0;
        size_t s0=at>600?at-600:0;
        string ctx=best_body.substr(s0,std::min<size_t>(1200,best_body.size()-s0));
        std::fprintf(cf,"%s\t%s\t%s\t%s=%d (%s)\n",
            term.c_str(),best_url.c_str(),tsv_escape(ctx).c_str(),
            term.c_str(),best_h,why.c_str());
        got++;
    }
    fclose(cf);
    std::printf("webfetch: 文脈 %d / %zu 語。context.tsv を見よ\n",got,queries.size());
    return got>0?0:1;
}
