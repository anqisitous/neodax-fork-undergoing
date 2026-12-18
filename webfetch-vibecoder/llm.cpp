// llm.cpp — 回路選択器。確率モデル (AI モデル) ではなく、**セグ木で
// 回路を選ぶ**。評価関数は持たない (重みづけ・スコア式は書かない)。
//
// やりたいこと:
//   渡すのは **回路** — 助詞の回路 (語+助詞)、コードの回路 (識別子の連なり)、
//   用語の回路 (用語の連なり)。コーパスから 1 本ずつ切り出し、

// 出力 (1 行 = 1 単位, **hex**: フィールドは 16 進にして空白で区切る。
// TAB や改行をエスケー
//   draft.txt     つないだ全文 (そのまま読める)
//
// 使い方:
//   ./llm <要件ファイル> [コーパスファイル...]
//     context.tsv が同じディレクトリにあれば文脈として自動で足す。
//
// ビルド: Makefile を使う。
#include <algorithm>
#include <dirent.h>
#include <sys/stat.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

using std::string;
using std::vector;

static int u8len(unsigned char c){
    return c<0x80?1:(c<0xE0?2:(c<0xF0?3:4));
}

// ---- hex の道具: 1 行 = 1 単位, フィールドは 16 進で空白区切り ----
static string hex_enc(const string& s){
    static const char* H="0123456789abcdef";
    string out;
    for(unsigned char c:s){ out+=H[c>>4]; out+=H[c&15]; }
    return out;
}
static string hex_dec(const string& s){
    string out; int v=-1;
    for(char c:s){
        int d=(c<='9')?c-'0':((c|32)-'a'+10);
        if(v<0){ v=d; continue; }
        out+=(char)((v<<4)|d); v=-1;
    }
    return out;
}
// 列が hex なら戻し、違えば生のまま返す (旧形式も読める。hexio.hpp と同じ形)
static string hex_maybe(const string& s){
    if(s.empty()||(s.size()&1)) return s;
    for(char c:s)
        if(!((c>='0'&&c<='9')||(c>='A'&&c<='F')||(c>='a'&&c<='f'))) return s;
    return hex_dec(s);
}
static void hex_line(FILE* f,const vector<string>& fields){
    if(!f) return;
    for(size_t i=0;i<fields.size();i++){
        if(i) fputc(' ',f);
        std::fputs(hex_enc(fields[i]).c_str(),f);
    }
    fputc('\n',f);
}
// 足跡: 段 \t 語 \t 結果 \t 値 を 1 行 (hex) で落とす
static void run_hex(const string& stage,const string& term,
                    const string& verdict,const string& value){
    FILE* f=fopen("run.hex","ab");
    hex_line(f,{stage,term,verdict,value});
    if(f) fclose(f);
}

static bool read_all(const char* path,string& out){
    FILE* f=fopen(path,"rb");
    if(!f) return false;
    char buf[65536]; size_t n;
    while((n=fread(buf,1,sizeof(buf),f))>0) out.append(buf,n);
    fclose(f);
    return true;
}

// ---- セグ木 (区間 max, 値=数, 添字=候補番号) ----
// 選択はこれ 1 本。値を比べる以外の演算 (正規化・加算・重み) はない。
struct Seg2 {
    int n=1; vector<std::pair<long long,int>> t;   // (値, 添字)
    void build(int m){
        n=1; while(n<std::max(1,m)) n<<=1;
        t.assign(2*n,{-1,-1});
    }
    void set(int i,long long v){
        for(t[n+i]={v,i}, i+=n, i>>=1; i>=1; i>>=1)
            t[i]=std::max(t[2*i],t[2*i+1]);
    }
    // 全域 max。候補が空なら 添字=-1
    std::pair<long long,int> rmax(){ return t[1]; }
};

// ---- トークン化: ASCII は 1 語、日本語は 1 字、文の切れ目は <eos> ----
static vector<string> tokenize(const string& text){
    vector<string> out;
    size_t i=0;
    while(i<text.size()){
        unsigned char c=(unsigned char)text[i];
        if(c=='\n'||c=='\r'){ out.push_back("<eos>"); i++; continue; }
        if(c<0x80){
            if(isalnum(c)||c=='_'){
                size_t j=i;
                while(j<text.size()){
                    unsigned char d=(unsigned char)text[j];
                    if(isalnum(d)||d=='_') j++; else break;
                }
                string w=text.substr(i,j-i);
                std::transform(w.begin(),w.end(),w.begin(),::tolower);
                out.push_back(w);
                i=j; continue;
            }
            if(strchr("。！？.!?",c)){ out.push_back("<eos>"); i++; continue; }
            i++; continue;
        }
        int L=u8len(c);
        if(i+L>text.size()) break;
        out.push_back(text.substr(i,L));
        i+=L;
    }
    vector<string> clean;
    for(const string& t:out){
        if(t=="<eos>"&&!clean.empty()&&clean.back()=="<eos>") continue;
        clean.push_back(t);
    }
    return clean;
}

// 助詞: これで回路を切る (長いものから先に照合)
static const char* JOSHI[]={
    "において","について","によって","としては","ならば","までも",
    "から","より","って","として","などの","また","ので","のに",
    "の","に","へ","を","が","は","で","と","も","や","か","ば","ね","よ"};

static bool is_joshi(const string& t){
    for(const char* j:JOSHI) if(t==j) return true;
    return false;
}
static bool is_ascii_tok(const string& t){
    return t!="<eos>"&&(unsigned char)t[0]<0x80;
}

// ---- 回路 ----
struct Cir {
    string type;          // code | joshi | term | bridge
    vector<string> items; // 項の並び
    string sig() const{   // 1 行 1 単位の名 (種 + 項の並び)
        string s=type;
        for(const string& it:items) s+="\x01"+it;
        return s;
    }
    string entry() const{ return items.front(); }
    string exit()  const{ return items.back(); }
};

static std::map<string,Cir> bysig;                    // sig → 回路
static std::map<string,long long> circount;           // sig → 出現数
static std::map<string,std::map<string,long long>> link;   // 出口 → 入口 → 接続数
static std::map<string,long long> entrytot;           // 入口 → 合計接続数 (繋げる回路を作るときの種)

static void put_cir(const Cir& c,string* prev_exit){
    string s=c.sig();
    Cir& reg=bysig[s];
    if(reg.items.empty()) reg=c;
    circount[s]++;
    entrytot[c.entry()]++;
    if(prev_exit&&!prev_exit->empty()){
        link[*prev_exit][c.entry()]++;
    }
    if(prev_exit) *prev_exit=c.exit();
}

// コーパス (トークン列) から回路を切り出し、端点のつながりを数える。
// 学習元の許可が引数: コードの回路はコードの reference からのみ、
// 助詞 (文法) の回路は文法の学習元からのみ切り出す。用語はどちらからも。
static void learn(const vector<string>& toks,bool allow_code,bool allow_joshi){
    string pexit; string* prev_exit=&pexit;
    size_t i=0;
    while(i<toks.size()){
        if(toks[i]=="<eos>"){
            pexit.clear();                 // 文をまたぐ接続は数えない
            i++; continue;
        }
        Cir c;
        if(is_ascii_tok(toks[i])){         // コードの回路: 識別子の連なり
            if(!allow_code){               // 許可のない学習元からは作らない
                while(i<toks.size()&&is_ascii_tok(toks[i])) i++;
                continue;
            }
            c.type="code";
            while(i<toks.size()&&is_ascii_tok(toks[i])) c.items.push_back(toks[i++]);
        }else{
            // 日本語: 助詞の手前までを 1 つの回路に。助詞は次の回路の入口に
            // 立たない (助詞の回路は 「語+助詞」 で出口が助詞になる)
            size_t j=i;
            while(j<toks.size()&&!is_ascii_tok(toks[j])&&toks[j]!="<eos>") j++;
            // 連なりの途中に助詞があれば、そこで切る
            size_t cut=j;
            for(size_t k=i;k<j;k++){
                if(is_joshi(toks[k])){
                    // 助詞が末尾なら語+助詞の回路、途中なら助詞で打ち切る
                    cut=k+1; break;
                }
            }
            c.type=(cut<j||(cut>i&&is_joshi(toks[cut-1])))?"joshi":"term";
            if(c.type=="joshi"&&!allow_joshi) c.type="term";   // 文法の許可がないなら用語として数える
            for(size_t k=i;k<cut;k++) c.items.push_back(toks[k]);
            i=cut;
            if(c.items.empty()){ i=j; continue; }
        }
        if(c.items.empty()){ i++; continue; }
        put_cir(c,prev_exit);
    }
}

// ---- 学習元を探す関数群 ------------------------------------------------
// sources.tsv が学習元の目録 (1 行 = 1 学習元):
//   名前 \t 種(code|grammar) \t URLの形(%s が語の位置) \t 連続失敗数
// **データなので消しても実行経路は残る**。判定はこの下の probe が行い、
// 良くない学習元は neodax 自身が目録から削除する (fail 2 回で行ごと消す)。

struct Src { string name,type,tmpl; int fails=0; bool ok=false; };

static vector<Src> g_srcs;

// 既定の学習元 (sources.tsv が無いときだけ使う種。判定後に書き戻す)
static void seed_sources(){
    g_srcs.clear();
    g_srcs.push_back({"cppreference-ja","code",
        "https://ja.cppreference.com/mwiki/api.php?action=opensearch&limit=3&format=json&search=%s",0});
    g_srcs.push_back({"cppreference-en","code",
        "https://en.cppreference.com/mwiki/api.php?action=opensearch&limit=3&format=json&search=%s",0});
    g_srcs.push_back({"jawikipedia","grammar",
        "https://ja.wikipedia.org/w/api.php?action=opensearch&limit=3&format=json&search=%s",0});
}

static void read_sources(){
    g_srcs.clear();
    FILE* f=fopen("sources.hex","rb");
    if(f){
        char line[65536];
        while(fgets(line,sizeof(line),f)){
            size_t L=strlen(line); while(L&&(line[L-1]=='\n'||line[L-1]=='\r')) line[--L]=0;
            if(!L) continue;
            // hex: フィールドは 16 進で空白区切り (名前 種 URL 失敗数)
            string ln(line,L);
            vector<string> fs; size_t p=0;
            while(p<L){
                size_t e=ln.find(' ',p);
                if(e==string::npos) e=L;
                if(e>p) fs.push_back(hex_dec(ln.substr(p,e-p)));
                p=e+1;
            }
            if(fs.size()<3) continue;
            Src s; s.name=fs[0]; s.type=fs[1]; s.tmpl=fs[2];
            if(fs.size()>3) s.fails=atoi(fs[3].c_str());
            g_srcs.push_back(s);
        }
        fclose(f);
    }
    if(g_srcs.empty()) seed_sources();
}

// 目録を書き戻す。fail 2 回の学習元は **行ごと削除** (自身で消す)
static void write_sources(){
    vector<Src> keep;
    for(const Src& s:g_srcs) if(s.fails<2) keep.push_back(s);
    FILE* f=fopen("sources.hex","wb");
    if(f){
        for(const Src& s:keep)
            hex_line(f,{s.name,s.type,s.tmpl,std::to_string(s.fails)});
        fclose(f);
    }
    if(keep.size()!=g_srcs.size()){
        run_hex("source","(削除)","removed",
            "学習元 "+std::to_string(g_srcs.size()-keep.size())
            +" 個を連続失敗で目録から消した");
    }
    g_srcs=keep;
}

// 取得: curl 1 枚 (webfetch と同じシステム curl。8 秒打ち切り)
// cookie.tsv (<host>\t<cookie>) があれば host に合う cookie を付ける
// (read_cookie.py が落とす。kotoba の webfetch と同じ経路)
static string cookie_for(const string& url){
    static std::map<string,string> g_cookies;
    static bool loaded=false;
    if(!loaded){
        loaded=true;
        if(FILE* f=fopen("cookie.tsv","rb")){
            char line[65536];
            while(fgets(line,sizeof(line),f)){
                string s(line);
                while(!s.empty()&&(s.back()=='\n'||s.back()=='\r')) s.pop_back();
                size_t t=s.find('\t');
                if(t!=string::npos) g_cookies[hex_maybe(s.substr(0,t))]=hex_maybe(s.substr(t+1));
            }
            fclose(f);
        }
    }
    string host=url;
    size_t a=host.find("://");
    if(a!=string::npos) host=host.substr(a+3);
    size_t b=host.find('/');
    if(b!=string::npos) host=host.substr(0,b);
    for(size_t i=host.size();;){
        auto it=g_cookies.find(host.substr(0,i));
        if(it!=g_cookies.end()) return it->second;
        size_t d=host.rfind('.',i-2);
        if(d==string::npos||d==0) break;
        i=d;
    }
    return "";
}
static string src_get(const string& url){
    string cmd="curl -sL -m 8 -A 'Mozilla/5.0 (Macintosh) Chrome/124'";
    string ck=cookie_for(url);
    if(!ck.empty()) cmd+=" -H 'Cookie: "+ck+"'";
    cmd+=" '"+url+"'";
    FILE* f=popen(cmd.c_str(),"r");
    if(!f) return "";
    string out; char buf[8192]; size_t n;
    while((n=fread(buf,1,sizeof(buf),f))>0) out.append(buf,n);
    pclose(f);
    if(out.size()>200000) out.resize(200000);
    return out;
}

static string url_escape(const string& s){
    string out;
    for(char c:s){
        if(isalnum((unsigned char)c)||strchr("-_.~",(int)c)) out+=c;
        else { char b[8]; std::snprintf(b,sizeof(b),"%%%02X",(unsigned char)c); out+=b; }
    }
    return out;
}

// 応答を整形して URL 一覧にする。読む口は 1 か所 (opensearch 配列) なので、
// 形が違う応答は先に opensearch の形へ正規化してから同じ口に渡す。
static void shape_to_opensearch(string& js){
    // GitHub 検索 API: items[].html_url を opensearch の第 3 配列の形へ
    if(js.find("\"items\"")!=string::npos){
        string urls; size_t p=0;
        while((p=js.find("\"html_url\"",p))!=string::npos){
            size_t q=js.find('"',p+10);
            if(q==string::npos) break;
            size_t e=js.find('"',q+1);
            if(e==string::npos) break;
            string u=js.substr(q+1,e-q-1);
            // owner のプロフィール URL (パス 1 段) はコードを持たないので外す
            size_t sp=u.find("://");
            if(sp!=string::npos){
                size_t pp=u.find('/',sp+3);
                if(pp!=string::npos&&u.find('/',pp+1)==string::npos){ p=e+1; continue; }
            }
            urls+="\""+u+"\",";
            p=e+1;
        }
        if(!urls.empty()){ js="[[],[\""+url_escape("整形")+"\"],["+urls+"\"\"]]"; return; }
    }
    // HTML (DDG 等): <a href="..."> を opensearch の第 3 配列の形へ
    if(js.find('<')!=string::npos){
        string urls; size_t p=0;
        while((p=js.find("href=\"http",p))!=string::npos){
            size_t b=p+6,e=js.find('"',b);
            if(e==string::npos) break;
            string u=js.substr(b,e-b);
            // DDG のリダイレクト (/l/?uddg=) は実 URL を取り出す
            if(u.find("uddg=")!=string::npos){
                size_t k=u.find("uddg=")+5;
                size_t m=u.find('&',k);
                string dec=u.substr(k,m==string::npos?string::npos:m-k);
                // %XX を戻す (URL デコード)
                string real; for(size_t i=0;i<dec.size();i++){
                    if(dec[i]=='%'&&i+2<dec.size()){
                        char hx[3]={dec[i+1],dec[i+2],0};
                        real+=(char)strtol(hx,nullptr,16); i+=2;
                    } else if(dec[i]=='+') real+=' ';
                    else real+=dec[i];
                }
                u=real;
            }
            if(u.find("duckduckgo.com")==string::npos) urls+="\""+u+"\",";
            p=e+1;
        }
        if(!urls.empty()){ js="[[],[\""+url_escape("整形")+"\"],["+urls+"\"\"]]"; return; }
    }
}

// opensearch の URL 配列を抜く (webfetch と同じ形の応答)
static vector<string> opensearch_urls(const string& tmpl,const string& term){
    vector<string> out;
    string js=src_get(tmpl.find("%s")!=string::npos
        ?tmpl.substr(0,tmpl.find("%s"))+url_escape(term)+tmpl.substr(tmpl.find("%s")+2):tmpl);
    if(js.empty()) return out;
    shape_to_opensearch(js);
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

// コードらしさ: std:: と <code>/; の密度 (reference 判定)
static long long code_marks(const string& s){
    long long n=0;
    for(size_t p=s.find("std::");p!=string::npos;p=s.find("std::",p+5)) n++;
    for(size_t p=s.find("<code");p!=string::npos;p=s.find("<code",p+5)) n++;
    for(size_t p=s.find("<pre");p!=string::npos;p=s.find("<pre",p+4)) n++;
    return n;
}

// 文法らしさ: 助詞が 100 字に何回出るか (日本語の文の判定)
static double joshi_density(const string& s){
    static const char* J[]={"の","は","が","を","に","で","と"};
    long long total=0; size_t chars=0;
    for(size_t i=0;i<s.size();){
        unsigned char c=(unsigned char)s[i];
        int L=u8len(c);
        if(c>=0x80) chars++;
        i+=L;
    }
    if(chars<200) return 0;   // 短すぎる頁は判定しない
    for(const char* j:J){
        for(size_t p=s.find(j);p!=string::npos;p=s.find(j,p+strlen(j))) total++;
    }
    return (double)total*100.0/(double)chars;
}

// codeload の tarball を 1 回だけ取り、展開した木をキャッシュする。
// probe と gather が同じ学習元を 2 度取らない (無駄を増やさない)。
// キャッシュは学習元 1 個分 (tmpl が替わったら張り直し)。
static string g_tree_tmpl;
static string g_tree_dir;
static void drop_tree(){
    if(!g_tree_dir.empty())
        std::system(("rm -rf '"+g_tree_dir+"' "+g_tree_dir+".tgz 2>/dev/null").c_str());
    g_tree_dir.clear(); g_tree_tmpl.clear();
}
static void walk_code(const string& dir,long long& marks,string& body,int& files){
    DIR* d=opendir(dir.c_str());
    if(!d) return;
    struct dirent* e;
    while((e=readdir(d))!=nullptr){
        string n=e->d_name;
        if(n=="."||n=="..") continue;
        string p=dir+"/"+n;
        struct stat st{};
        if(stat(p.c_str(),&st)!=0) continue;
        if(S_ISDIR(st.st_mode)){ walk_code(p,marks,body,files); continue; }
        // ソースの形だけ読む (拡張で絞る。データに名前を増やさない)
        size_t dot=n.rfind('.');
        if(dot==string::npos) continue;
        string ext=n.substr(dot);
        if(ext!=".cpp"&&ext!=".hpp"&&ext!=".h"&&ext!=".c"&&ext!=".cc"&&ext!=".js"&&ext!=".py"&&ext!=".ts") continue;
        if(st.st_size<10||st.st_size>200000) continue;
        FILE* f=fopen(p.c_str(),"rb");
        if(!f) continue;
        string t; char buf[8192]; size_t r;
        while((r=fread(buf,1,sizeof(buf),f))>0) t.append(buf,r);
        fclose(f);
        for(size_t q=t.find("std::");q!=string::npos;q=t.find("std::",q+5)) marks++;
        if(body.size()<2000000){ body+="\n"+t; files++; }
    }
    closedir(d);
}
// 種 codeload: tarball を取り、展開したディレクトリを返す (失敗は "")
static string fetch_tree(const string& tmpl){
    if(g_tree_tmpl==tmpl&&!g_tree_dir.empty()) return g_tree_dir;   // 1 回だけ取る
    drop_tree();
    string dir="/tmp/nx-learn";
    std::system(("rm -rf '"+dir+"' "+dir+".tgz 2>/dev/null").c_str());
    if(std::system(("curl -sL -m 60 -A 'Mozilla/5.0 (Macintosh) Chrome/124' '"+tmpl+"' -o "+dir+".tgz").c_str())!=0)
        return "";
    if(std::system(("mkdir -p "+dir+" && tar -xzf "+dir+".tgz -C "+dir+" 2>/dev/null").c_str())!=0)
        return "";
    g_tree_tmpl=tmpl; g_tree_dir=dir;
    return dir;
}

// 学習元 1 個を試す: 語で 1 枚引き、種ごとの正しさを確かめる。
// 正しさの基準は内容の形 (コードなら std::/<code> の有無、文法なら
// 助詞の密度)。だめなら fail を数え、2 回で目録から消える。
static void probe_source(Src& s,const string& term){
    bool good=false;
    if(s.type=="codeload"){
        // リポジトリの木そのものを判定する (語で URL を引かない)
        string body; int files=0;
        long long marks=0;
        string dir=fetch_tree(s.tmpl);
        if(!dir.empty()) walk_code(dir,marks,body,files);
        good=(marks>=5&&files>0);
    } else {
        auto urls=opensearch_urls(s.tmpl,term);
        for(const string& u:urls){
            string page=src_get(u);
            if(page.empty()) continue;
            if(s.type=="code")  good=code_marks(page)>=5;
            else                good=joshi_density(page)>=1.0;
            if(good) break;
        }
    }
    s.ok=good;
    if(!good) s.fails++;
    run_hex("source","(probe)",good?"ok":"fail",
        s.name+" ["+s.type+"] 語="+term+(good?"":" (fail 2 で目録から消える)"));
}

// 正しい学習元 (ok) から本文を 1 枚ずつ集める。種ごとのコーパスになる
static string gather_corpus(const string& type,const string& term){
    string out;
    int got=0;
    for(Src& s:g_srcs){
        if(!(s.type==type||(type=="code"&&s.type=="codeload"))||!s.ok||got>=2) continue;
        if(s.type=="codeload"){
            // probe で取った木をそのまま読む (取り直さない)
            string body; int files=0;
            long long marks=0;
            string dir=fetch_tree(s.tmpl);
            if(!dir.empty()) walk_code(dir,marks,body,files);
            if(files>0){ out+="\n"+body; got++; }
            continue;
        }
        auto urls=opensearch_urls(s.tmpl,term);
        for(const string& u:urls){
            string page=src_get(u);
            if(page.empty()) continue;
            out+="\n"+page;
            got++;
            break;   // 学習元 1 個につき 1 枚
        }
    }
    run_hex("source","(gather)",got>0?"ok":"none",
        "種="+type+" 語="+term+" から "+std::to_string(got)+" 枚");
    return out;
}

// ---- 選択: セグ木 1 回の max で決める。評価関数なし ----
// タブーは **接続 (辺)** だけ。同じ回路も別の辺から入ればもう回せる
// (別の構造なら同じ関数でループしてよい)。回路の禁止はしない。

static std::set<string> used_edge;   // 出口 \x01 入口

// 出口から候補を集め、セグ木で接続数最大の入口を選ぶ。
// 戻り値: (入口, 接続数)。候補がなければ (-1, "")
static std::pair<long long,string> pick_entry(const string& exit){
    auto it=link.find(exit);
    if(it==link.end()||it->second.empty()) return {-1,""};
    vector<string> names;
    Seg2 sg; sg.build((int)it->second.size());
    int k=0;
    for(const auto& kv:it->second){
        if(used_edge.count(exit+"\x01"+kv.first)) continue;   // 通った接続は捨てる
        sg.set(k++,kv.second), names.push_back(kv.first);
    }
    auto best=sg.rmax();
    if(best.second<0) return {-1,""};
    return {best.first,names[best.second]};
}

// 入口を共有する回路のうち、出現数最大のものをセグ木で選ぶ
static string pick_cir(const string& entry){
    vector<string> sigs;
    for(const auto& kv:bysig)
        if(kv.second.entry()==entry) sigs.push_back(kv.first);
    if(sigs.empty()) return "";
    Seg2 sg; sg.build((int)sigs.size());
    for(size_t k=0;k<sigs.size();k++) sg.set((int)k,circount[sigs[k]]);
    auto best=sg.rmax();
    if(best.second<0) return "";
    return sigs[best.second];
}

// 全体で出現数最大の入口を 1 本のセグ木で選ぶ (繋げる回路の種)
static string pick_any_entry(){
    vector<string> names;
    Seg2 sg; sg.build((int)entrytot.size());
    int k=0;
    for(const auto& kv:entrytot) sg.set(k++,kv.second), names.push_back(kv.first);
    auto best=sg.rmax();
    if(best.second<0) return "";
    return names[best.second];
}

// 出力テキスト: 項の並びをつなげる (ASCII と日本語の境にだけ空白)
static string join_items(const vector<string>& items){
    string out;
    for(const string& t:items){
        if(out.empty()){ out=t; continue; }
        bool p_ascii=(unsigned char)out[out.size()-1]<0x80;
        bool t_ascii=is_ascii_tok(t);
        if(p_ascii!=t_ascii||(p_ascii&&t_ascii)) out+=" ";
        out+=t;
    }
    return out;
}

int main(int argc,char** argv){
    if(argc<2){
        std::fprintf(stderr,
            "llm: 使い方 ./llm <要件ファイル> [コーパスファイル...]\n"
            "  要件 + context.tsv (あれば) から回路 (助詞/コード/用語) を切り出し\n"
            "  circuits.tsv と links.tsv に落とし、セグ木で回路を選んで draft.txt を出す。\n"
            "  確率モデルではない。評価関数は持たない (数の argmax のみ)。\n");
        return 2;
    }
    run_hex("llm","(開始)","started",argv[1]);

    string corpus;
    if(!read_all(argv[1],corpus)){
        std::fprintf(stderr,"llm: 要件ファイル %s を開けない\n",argv[1]);
        return 2;
    }
    for(int k=2;k<argc;k++){
        string t;
        if(read_all(argv[k],t)){ corpus+="\n"; corpus+=t; }
    }
    int ctxlines=0;
    { string ctx;   // webfetch の出力 (TSV のまま): 3 列目以降をコーパスに足す
      if(read_all("context.tsv",ctx)){
          size_t p=0;
          while(p<ctx.size()){
              size_t e=ctx.find('\n',p);
              if(e==string::npos) e=ctx.size();
              string line=ctx.substr(p,e-p); p=e+1;
              size_t t1=line.find('\t'); if(t1==string::npos) continue;
              size_t t2=line.find('\t',t1+1); if(t2==string::npos) continue;
              corpus+="\n"+line.substr(t2+1);
              ctxlines++;
          }
      } }
    // エスケープを戻す (\n → 改行, \t → TAB, \\ → \, \p → |)
    { string out; bool esc=false;
      for(char c:corpus){
          if(esc){
              if(c=='n') out+='\n';
              else if(c=='t') out+='\t';
              else if(c=='p') out+='|';
              else out+=c;
              esc=false; continue;
          }
          if(c=='\\'){ esc=true; continue; }
          out+=c;
      }
      corpus=out; }

    // 学習元を探す (思考に組み込まれた段):
    //   1. sources.tsv を読む (なければ既定の種を使う)
    //   2. 語で probe し、種ごとの正しさで判定 (fail 2 回で自身が削除)
    //   3. ok な学習元から本文を集め、種ごとのコーパスにする
    read_sources();
    vector<string> terms;
    { FILE* f=fopen("terms.tsv","rb");   // vibecoder が抽出した語を優先
      if(f){
          char line[4096];
          while(fgets(line,sizeof(line),f)&&terms.size()<2){
              char* tab=(char*)strchr(line,'\t');
              if(tab) *tab=0;
              size_t L=strlen(line);
              while(L&&(line[L-1]=='\n'||line[L-1]=='\r')) line[--L]=0;
              if(L) terms.push_back(line);
          }
          fclose(f);
      } }
    if(terms.empty()){
        for(const string& t:tokenize(corpus.substr(0,std::min<size_t>(200,corpus.size())))){
            if(t=="<eos>"||t.size()<2) continue;
            terms.push_back(t);
            if(terms.size()>=1) break;
        }
    }
    for(Src& s:g_srcs) probe_source(s,terms.empty()?string("cpp"):terms.front());
    write_sources();

    // 学習: 種ごとに分ける。文法 (助詞) は文法の学習元から、コードは
    // コードの reference からのみ。要件と context.tsv は文法と用語の corpus
    string code_corpus=gather_corpus("code",terms.empty()?string("cpp"):terms.front());
    drop_tree();   // 展開した木は読み終わったら消す (消しても経路は残る)
    string grammar_corpus=corpus+gather_corpus("grammar",terms.empty()?string("cpp"):terms.front());
    vector<string> toks_grammar=tokenize(grammar_corpus);
    vector<string> toks_code=tokenize(code_corpus);
    if(toks_grammar.size()+toks_code.size()<10){
        std::fprintf(stderr,"llm: 学習するテキストが足りない (%zu トークン)\n",
            toks_grammar.size()+toks_code.size());
        run_hex("llm","(学習)","fail","トークン "
            +std::to_string(toks_grammar.size()+toks_code.size())+" では足りない");
        return 1;
    }
    learn(toks_grammar,false,true);   // 助詞と用語は文法の学習元から
    learn(toks_code,true,false);      // コードの回路は reference からのみ

    // 目録を落とす (hex データなので消しても実行経路は残る)
    { FILE* f=fopen("circuits.hex","wb");
      if(f){
          for(const auto& kv:bysig)
              hex_line(f,{kv.first,kv.second.type,
                  join_items(kv.second.items),std::to_string(circount[kv.first])});
          fclose(f);
      } }
    { FILE* f=fopen("links.hex","wb");
      if(f){
          for(const auto& kv:link)
              for(const auto& nv:kv.second)
                  hex_line(f,{kv.first,nv.first,std::to_string(nv.second)});
          fclose(f);
      } }
    run_hex("llm","(学習)","ok","回路 "+std::to_string(bysig.size())
        +" / 接続 "+std::to_string(link.size())+" 種 (文脈 "+std::to_string(ctxlines)+" 行)");

    // 種: 要件の先頭の方の項で、回路の入口になっているもの
    string seed_entry;
    { string head=corpus.substr(0,std::min<size_t>(200,corpus.size()));
      for(const string& t:tokenize(head)){
          if(t=="<eos>"||t.size()<2) continue;
          if(entrytot.count(t)){ seed_entry=t; break; }
      } }
    if(seed_entry.empty()){
        auto any=pick_any_entry();
        seed_entry=any;
        run_hex("llm","(種)","fallback",
            "要件に回路の入口がなく、最大頻度の入口 "+any+" から始める");
    }

    // 生成: 回路をつなぐ。出口から候補がなくなったら繋げる回路を作る。
    // 同じ回路がもう回ってきたら、**その環を 1 つの関数テンプレにまとめる**
    // (入力=環の入口, 出力=環の出口, 本体=環の回路の並び)。ループは
    // 禁止しない。まとめたテンプレは templates.tsv に残り、次から
    // 1 本の回路として選べる。
    FILE* pf=fopen("path.hex","wb");
    FILE* tf=fopen("templates.hex","wb");
    FILE* rf=fopen("reserved.hex","wb");   // 分岐が多くて使わないテンプレ (refine 用)
    string draft=seed_entry;
    string exit=seed_entry;
    int steps=0,broken=0,bridged=0,funcs=0;
    vector<string> path_sig;   // これまでに選んだ回路の sig (環の検出用)
    const int MAXCIR=24;
    const size_t AMBIG=3;      // 出口の分岐がこれ以上なら「わからない」
    while(steps<MAXCIR){
        auto pe=pick_entry(exit);
        string entry; long long conn=0; bool made=false;
        if(pe.first<0){
            // 途切れた回路 → 繋げる回路を作る
            broken++;
            auto any=pick_any_entry();
            if(any.empty()) break;
            entry=any; conn=0; made=true;
            if(!draft.empty()&&draft.compare(draft.size()-3,3,"。")!=0) draft+="";
        }else{
            entry=pe.second; conn=pe.first;
        }
        string sig=pick_cir(entry);
        if(sig.empty()) break;
        // 環の検出: この sig はもう経路にあるか。
        // **助詞の回路は環にしない** (文法は安定して繰り返してよい。
        // テンプレや refine 対象にはしない。体になるのは用語とコードだけ)
        size_t at=std::find(path_sig.begin(),path_sig.end(),sig)-path_sig.begin();
        if(at<path_sig.size()&&bysig[sig].type!="joshi"){
            // 環 → 関数テンプレにまとめる。入力/出力は端点、本体は環の並び
            Cir fn; fn.type="func";
            for(size_t k=at;k<path_sig.size();k++){
                const Cir& pc=bysig[path_sig[k]];
                for(const string& it:pc.items) fn.items.push_back(it);
            }
            fn.items.push_back(bysig[sig].items.front());   // 環を閉じる項
            funcs++;
            string fin=fn.entry(),fout=fn.exit(),fbody=join_items(fn.items);
            // 出力が分岐するテンプレは **使わない**: a → b,c,d のように
            // 出口から先の可能性が多すぎて、どれが正しいかこの場では
            // 分からない。選択の候補に入れず、refine 用として
            // reserved.hex に残す (消しても実行経路は残る。後で見直せる)
            size_t branches=link.count(fout)?link[fout].size():0;
            if(branches>=AMBIG){
                hex_line(rf,{fn.sig(),fin,fout,fbody,"分岐 "+std::to_string(branches)});
                hex_line(pf,{"reserved",std::to_string(steps+1),"func",
                    fbody+" (入力 "+fin+" → 出力 "+fout+", 分岐 "
                    +std::to_string(branches)+")","0"});
                run_hex("llm","(テンプレ)","reserve",
                    "出口 "+fout+" の分岐が "+std::to_string(branches)
                    +" で定まらない — reserved.hex へ (refine 後に使える)");
                draft+=" ["+fbody+"]?";
                steps++;
                break;
            }
            string fsig=fn.sig();
            if(bysig.find(fsig)==bysig.end()){ bysig[fsig]=fn; circount[fsig]=0; }
            circount[fsig]++;
            if(tf) hex_line(tf,{fsig,fin,fout,fbody,std::to_string(circount[fsig])});
            if(pf) hex_line(pf,{"template",std::to_string(steps+1),"func",
                fbody+" (入力 "+fin+" → 出力 "+fout+")","0"});
            run_hex("llm","(テンプレ)","ok",
                "環 "+std::to_string(path_sig.size()-at)
                +" 本を関数にまとめた (入力 "+fin+" / 出力 "+fout+")");
            draft+=" ["+fbody+"]";   // まとめた形で見せる
            steps++;
            break;   // 環は 1 つの関数にまとめた。この経路の生成は終わり
        }
        path_sig.push_back(sig);
        used_edge.insert(exit+"\x01"+entry);   // 辺のタブー (回路は禁止しない)
        const Cir& c=bysig[sig];
        string text=join_items(c.items);
        // つなぎ: 境だけ空白。繋げた回路は「、」が既についている
        if(made){ draft+=text; }
        else{
            bool p_j=(unsigned char)draft[draft.size()-1]>=0x80;
            bool t_j=(unsigned char)text[0]>=0x80;
            if(!p_j&&!t_j) draft+=" ";
            else if(p_j!=t_j) draft+=" ";
            draft+=text;
        }
        exit=c.exit();
        steps++;
        if(pf) hex_line(pf,{made?"bridge":"circuit",std::to_string(steps),
            c.type,text,std::to_string(conn)});
        if(made) bridged++;
        // 文が閉じたら止める (<eos> は回路に入らないので出口で判断)
        if(exit.empty()) break;
    }
    if(pf) fclose(pf);
    if(tf) fclose(tf);
    if(rf) fclose(rf);
    if(!draft.empty()&&draft.compare(draft.size()-3,3,"。")!=0) draft+="。\n";
    else draft+="\n";
    { FILE* df=fopen("draft.txt","wb");
      if(df){ fwrite(draft.data(),1,draft.size(),df); fclose(df); } }
    run_hex("llm","(生成)",steps>0?"ok":"fail",
        "回路 "+std::to_string(steps)+" 本 (途切れ "+std::to_string(broken)
        +" / 繋げた "+std::to_string(bridged)
        +" / テンプレ "+std::to_string(funcs)+")");

    std::printf("llm: 回路 %zu / 接続 %zu 種 / つないだ回路 %d 本 (途切れ %d → 繋げた %d, 関数テンプレ %d)。\n"
        "circuits.hex / links.hex / templates.hex / path.hex / draft.txt を見よ\n",
        bysig.size(),link.size(),steps,broken,bridged,funcs);
    std::printf("%s",draft.c_str());
    return steps>0?0:1;
}