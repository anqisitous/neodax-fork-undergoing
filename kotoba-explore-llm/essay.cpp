// essay.cpp — 単体の論述生成器。vibe なしで 1 回のコンパイルで回る。
// 構成: fetch(キャッシュ付き) → 助詞セグ(助詞保持) → 文法規則学習(文末形/助詞接続)
//       → 文節遷移の探索木 → interest スコアで種を選び → ビームで文を閉じる。
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "logfmt.hpp"
#include "hexio.hpp"
#include "chain.hpp"



using std::string;

// ---- 速い道: 意味のつながりから直接組む (テキトー読み込ませ) ----
// connections.tsv (鎖の隣接語ペア) と hinshi.tsv (品詞の表) があれば、
// 全文の学習を飛ばして、修飾→動名詞→動詞 の順で文を 1 つ組んで出す。
// 戻り値: 1 = 組めた (本文の学習を飛ばしてよい), 0 = 表がない (従来の道)
static bool junk_word(const string& w){
    if(w.empty()) return true;
    if(w.size()>=3 && (unsigned char)w[0]==0xE3){ // ひらがな 1 字 (る/れ/ん/ら…)
        static const char* kana[]={"る","れ","ん","ら","り","の","は","が","を","に","と","で","た","な","い",0};
        for(int i=0;kana[i];i++) if(w==kana[i]) return true;
    }
    return false; // 長い語 (2 字以上の漢字連なり) は捨てない
}
static int quick_essay(void){
    FILE* kf=fopen("connections.tsv","rb");
    if(!kf) return 0;
    // 品詞の表 (語 → 修飾/動名詞/動詞)
    std::map<string,string> pos;
    { FILE* f=fopen("hinshi.tsv","rb");
      if(f){ char line[4096];
        while(fgets(line,sizeof(line),f)){
            string l(line);
            while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
            size_t t=l.find('\t'); if(t==string::npos) continue;
            pos[hex_maybe(l.substr(0,t))]=hex_maybe(l.substr(t+1));
        } fclose(f); } }
    // つながりを全部読む (語 → 次の語)。品詞が付いていない語は橋として通す
    // (テキトー読み込ませ — 表にない語で止めて文を 1 つも組まないより速い)
    std::map<string,std::vector<string>> next;
    int npairs=0;
    char line[8192];
    while(fgets(line,sizeof(line),kf)){
        string l(line);
        while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
        size_t t1=l.find('\t'); if(t1==string::npos) continue;
        size_t t2=l.find('\t',t1+1); if(t2==string::npos) continue;
        string a=hex_maybe(l.substr(0,t1)), b=hex_maybe(l.substr(t1+1,t2-t1-1));
        if(a.empty()||b.empty()) continue;
        if(junk_word(a)||junk_word(b)) continue;   // かな 1 字のくずは橋にしない
        // URL 断片と記号の塊は鎖に載せない (アドレスと表記ゆれは文にならない)
        auto urlish=[](const string& w){
            if(w.find("http")!=string::npos||w.find("www")!=string::npos) return true;
            if(w.find('/')!=string::npos||w.find('.')!=string::npos) return true;
            return w.find("・")!=string::npos;
        };
        if(urlish(a)||urlish(b)) continue;
        next[a].push_back(b); npairs++;
    }
    fclose(kf);
    if(npairs==0) return 0;
    // 文を組む: 品詞で 修飾→動名詞→動詞 を決められたら決める。
    // 表に語が 1 つも載らなかったら (辞書なしでは語の品詞は判定不可能 → fix 境界)、
    // 鎖をそのまま 2〜3 語で出す (テキトー読み込ませ — 止めるより速い)
    auto role=[](const std::map<string,string>& pos,const string& w)->string{
        auto it=pos.find(w); return it==pos.end()?string(""):it->second;
    };
    auto step=[&](const string& w)->string{
        auto it=next.find(w); if(it==next.end()) return string("");
        for(const auto& c:it->second) if(!junk_word(c)&&c!=w) return c;
        return string("");
    };
    FILE* f=fopen("quick_essay.txt","wb");
    int made=0; int tagged=0;
    for(const auto& kv:next){
        string head=kv.first;
        if(junk_word(head)) continue;
        string r=role(pos,head);
        string sent=head;
        string w=head;
        // 最長 3 段辿る (鎖として出す)
        for(int h=0;h<2;h++){
            string c=step(w);
            if(c.empty()) break;
            sent+="=="+c; w=c;
            string rc=role(pos,c);
            if(rc=="動詞") break;             // 動詞で止める
            if(rc=="動名詞"){                  // 動名詞の次は動詞を優先して探す
                auto it=next.find(c);
                if(it!=next.end()){
                    for(const auto& d:it->second)
                        if(!junk_word(d)&&d!=c){ sent+="=="+d; break; }
                }
                break;
            }
        }
        if(sent.find("==")==string::npos) continue;  // 1 語だけの文は出さない
        if(r!=""||role(pos,w)!="") tagged++;
        if(f) std::fprintf(f,"%s\n",sent.c_str());
        if(++made>=24) break;
    }
    if(f) fclose(f);
    std::fprintf(stderr,"[速い道] つながり %d 組から文 %d を quick_essay.txt に組んだ (本文の学習を飛ばす)\n",npairs,made);
    return made>0 ? 1 : 0;
}
// ---- 要件への 2 案 (同じ要件に両方掛けて比べる。判定が選ぶ) ----
// 案1: 要件そのものを効率化してから実装する (鎖に落として要約する)
// 案2: 要件を愚直に実装する。できない部分は fix で対処するとして境界を出す
// 出力は 1 行 1 単位で an.tsv に残す (消しても実行経路は残る)
static void emit_an(const string& reqfile){
    FILE* rf=fopen(reqfile.c_str(),"rb");
    if(!rf) return;   // 要件のファイルがなければ何もしない
    string req; char b[1<<16]; size_t n;
    while((n=fread(b,1,sizeof(b),rf))>0) req.append(b,n);
    fclose(rf);
    FILE* f=fopen("an.tsv","wb");
    if(!f) return;
    // 文に切る (句点)
    size_t p=0;
    while(p<req.size()){
        size_t e=req.find("。",p);
        string sent=req.substr(p,(e==string::npos?req.size():e)-p);
        if(e==string::npos) p=req.size(); else p=e+3;
        while(!sent.empty()&&(sent.back()=='\n'||sent.back()==' ')) sent.pop_back();
        if(sent.empty()) continue;
        // 案1: 鎖に落として効率化の形を提案する (読む量を減らす形)
        const string c=chain_of(sent);
        std::fprintf(f,"案1\t%s\t効率化=「%s」を鎖で読む形に替える\n",
            sent.c_str(),c.c_str());
        // 案2: 愚直に実装する。否定や不可能の語が載る文は fix の境界を出す
        const bool hard = sent.find("ない")!=std::string::npos
            || sent.find("不可能")!=std::string::npos
            || sent.find("できない")!=std::string::npos;
        if(hard)
            std::fprintf(f,"案2\t%s\tここまでは実装、ここから先は実装不可能。fix (観測→計画→修復→再観測) で対処する\n",
                sent.c_str());
        else
            std::fprintf(f,"案2\t%s\t愚直に実装する\n",sent.c_str());
    }
    fclose(f);
    std::fprintf(stderr,"[案] 要件に案1/案2を掛けて an.tsv に残した (判定が比べる)\n");
}
// ---- タグで層を切ってから鎖で絞り込む (R2) ----
// 読みの順: (1) 文タグ: 否定 (not) の鎖は読まない (対偶の深読みは次の巡)
//           (2) 鎖: 検索語の鎖と重ならない文 (重なり 2 未満) は読まない
// 1 行も残らなかった文脈は全部読む (鎖がない古いデータにも効くように)
static string filter_ctx_by_chain(const string& term,const string& ctx){
    const string tc=chain_of(term);
    if(tc.empty()) return ctx;
    string out; size_t p=0; int kept=0;
    while(p<ctx.size()){
        size_t e=ctx.find('\n',p); if(e==string::npos) e=ctx.size();
        string l=ctx.substr(p,e-p); p=e+1;
        if(l.empty()) continue;
        const string c=chain_of(l);
        if(c.empty()) continue;
        if(c.find("not")!=string::npos) continue;      // 層 1: 文タグ=否定
        if(chain_overlap(tc,c)<2) continue;            // 層 2: 鎖の重なり
        out+=l+"\n"; kept++;
    }
    return kept>0 ? out : ctx;
}
using std::vector;

static int u8len(unsigned char c){ return c<0x80?1:(c<0xE0?2:(c<0xF0?3:4)); }

static string strip_html(string h){
    string out; bool skip=false;
    for(size_t i=0;i<h.size();){
        if(h.compare(i,4,"<scr")==0||h.compare(i,4,"<sty")==0){
            size_t e=h.find('>',i); if(e==string::npos) break; i=e+1; continue; }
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

static string fetch_url(const string& url){
    string cmd="curl -s -m 25 -A 'Mozilla/5.0 (Macintosh) Chrome/124' '"+url+"'";
    string out; FILE* f=popen(cmd.c_str(),"r");
    if(!f) return out; char buf[8192]; size_t n;
    while((n=fread(buf,1,sizeof(buf),f))>0) out.append(buf,n);
    pclose(f);
    return strip_html(out);
}

struct Clause { string text; string joshi; };

// JSON は丸ごと切り捨てて読む: {...} の塊 (引用符を含み 80 字以上) は
// 文章でもコードでもないので、読み込む前に削除する。
static string strip_json(const string& text){
    string out;
    for(size_t i=0;i<text.size();){
        if(text[i]=='{'){
            int depth=0; size_t e=i;
            for(;e<text.size();e++){
                if(text[e]=='{') depth++;
                else if(text[e]=='}'){ depth--; if(depth==0){ e++; break; } }
            }
            string block=text.substr(i,e-i);
            if(block.size()>=80&&block.find('"')!=string::npos){ i=e; continue; }
            out+=text[i]; i++; continue;
        }
        out+=text[i]; i++;
    }
    return out;
}

int main(){
    // 所要の計測 (遅いのが一番の問題なので、段ごとに出す)
    auto t0=std::chrono::steady_clock::now();
    // ---- fetch (then/now: キャッシュがあれば再取得しない) ----
    string body;
    { FILE* pf=fopen("corpus_cpp.txt","rb");
      if(pf){ char b[1<<16]; size_t n; while((n=fread(b,1,sizeof(b),pf))>0) body.append(b,n); fclose(pf); } }
    if(body.empty()){
        body+=fetch_url("https://ja.wikipedia.org/wiki/%E3%83%93%E3%83%83%E3%83%88%E9%85%8D%E5%88%97");
        body+="\n";
        body+=fetch_url("https://ja.wikipedia.org/wiki/%E3%82%AD%E3%83%A3%E3%83%83%E3%82%B7%E3%83%A5%E3%83%A1%E3%83%A2%E3%83%AA");
        body+="\n";
        body+=fetch_url("https://cpprefjp.github.io/reference/vector/vector.html");
        body+="\n";
        body+=fetch_url("https://qiita.com/tags/vector");
    }
    {   // 会話コーパス (この文体) は常に合成する
        FILE* cf=fopen("corpus_chat.txt","rb");
        if(cf){ char b[1<<16]; size_t n; while((n=fread(b,1,sizeof(b),cf))>0) body.append(b,n); fclose(cf); } }

    // 速い道: つながりの表があれば本文の学習を飛ばす (テキトー読み込ませ)
    if(quick_essay()) return 0;

    // ---- 文脈 (webfetch.cpp が書いた context.tsv) をデータとして読む ----
    // 1 行 4 列: 語 \t 出典URL \t 文脈 (改行は "\n" の 2 文字) \t 選択理由。
    // 第 4 列は webfetch が残す選択根拠で、**文脈ではない**ので読み飛ばす。
    std::vector<std::pair<string,string>> contexts;   // (語, 文脈)
    {
        FILE* xf=fopen("context.tsv","rb");
        if(xf){
            char line[65536];
            while(fgets(line,sizeof(line),xf)){
                string l(line);
                while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
                size_t t1=l.find('\t'); if(t1==string::npos) continue;
                size_t t2=l.find('\t',t1+1); if(t2==string::npos) continue;
                string term=l.substr(0,t1);
                size_t t3=l.find('\t',t2+1);
                string ctx=(t3==string::npos)?l.substr(t2+1):l.substr(t2+1,t3-t2-1);
                // エスケープを戻す
                for(size_t p=0;(p=ctx.find("\\n",p))!=string::npos;)
                    ctx.replace(p,2,"\n");
                // タグ→鎖の 2 段で読む前に絞る (全文を理解して待たない)
                ctx=filter_ctx_by_chain(term,ctx);
                contexts.push_back({term,ctx});
            }
            fclose(xf);
        }
    }
    // JSON は丸ごと切り捨ててから学習に回す (本文も文脈も同じ経路)
    body=strip_json(body);
    for(auto& ctxrow:contexts) ctxrow.second=strip_json(ctxrow.second);
    {   // then/now: 取ったコーパスを保存し、次回は再取得しない
        FILE* of=fopen("corpus_cpp.txt","wb");
        if(of){ fwrite(body.data(),1,body.size(),of); fclose(of); } }

    // ---- 助詞セグ (助詞保持) ----
    const vector<string> joshi={"において","について","によって","としては","ならば","までも",
        "の","に","へ","を","が","は","で","と","も","や","か","から","より","って","ば","ね","よ","として"};
    const string kutouten="。！？!?\n\r";
    vector<vector<Clause>> sents;
    auto segment=[&](const string& text){
        vector<vector<Clause>> out;
        vector<Clause> cur; string word;
        auto flush_word=[&]{ if(!word.empty()){ cur.push_back({word,""}); word.clear(); } };
        auto flush_sent=[&]{ flush_word(); if(!cur.empty()){ out.push_back(cur); cur.clear(); } };
        size_t i=0;
        while(i<text.size()){
            int len=u8len((unsigned char)text[i]);
            string ch=text.substr(i,len);
            if(kutouten.find(ch)!=string::npos){ flush_sent(); i+=len; continue; }
            if(ch=="、"){ flush_word(); i+=len; continue; }
            bool hit=false;
            for(const auto& j:joshi){
                if(i+j.size()<=text.size() && text.compare(i,j.size(),j)==0){
                    // 誤分割の防止: 直前が漢字の「でき/そう/よう」の続きなら助詞とみなさない
                    if(j=="で" && i+j.size()+3<=text.size() && text.compare(i+j.size(),3,"き")==0){ }
                    else {
                    flush_word();
                    if(!cur.empty()) cur.back().joshi=j;
                    i+=j.size(); hit=true; break; } } }
            if(!hit){ if((unsigned char)ch[0]>=33) word+=ch; i+=len; }
        }
        flush_sent();
        return out;
    };
    sents=segment(body);

    // ---- 文法規則の学習: 文末形集合 / 助詞接続統計 / 文節遷移木 ----
    std::set<string> endings;                       // 文末形
    std::map<string,std::map<string,int>> ctrans;   // 文節 -> 次文節
    std::map<string,std::map<string,int>> cjoshi;   // 文節 -> 助詞
    std::map<string,int> start_count;               // 文頭文節
    // 日本語比率: ひらがなを含む文だけ文法の学習に使う (規格書の英語は文法規則を汚す)
    auto ja_ratio=[&](const vector<Clause>& s)->double{
        int ja=0,total=0;
        for(const auto& c:s) for(size_t i=0;i<c.text.size();){
            int len=u8len((unsigned char)c.text[i]);
            string ch=c.text.substr(i,len);
            if(ch>="ぁ"&&ch<="ん") ja++;
            total++; i+=len; }
        return total?(double)ja/total:0.0; };
    // 学習は 1 文単位 (本文と、精査を通った文脈で同じ経路を使う)
    auto learn_sent=[&](const vector<Clause>& s){
        if(s.empty()||ja_ratio(s)<0.08) return;
        endings.insert(s.back().text);
        start_count[s.front().text]++;
        for(size_t i=0;i+1<s.size();i++){
            ctrans[s[i].text][s[i+1].text]++;
            if(!s[i].joshi.empty()) cjoshi[s[i].text][s[i].joshi]++;
        } };
    for(const auto& s:sents) learn_sent(s);
    // 文末になりやすい語尾 (規則): る/た/だ/い/う/す/れ/ます/ない
    auto good_ending=[&](const Clause& c){
        if(endings.count(c.text)) return true;
        string t=c.text.size()?c.text.substr(c.text.size()-u8len((unsigned char)c.text.back())):"";
        return t=="る"||t=="た"||t=="だ"||t=="い"||t=="う"||t=="す"||t=="れ"||(c.text.size()>=4 && (c.text.compare(c.text.size()-6,6,"ます")==0||c.text.compare(c.text.size()-6,6,"ない")==0));
    };

    // ---- コード文法の別エンジン (日本語の助詞セグとは独立) ----
    // コードはトークン列 (識別子・記号) として学ぶ。**文法が違うので
    // エンジンも別**: トークン遷移木 ctrans_code を作り、精査ではこの木の
    // 上にセグ木を置いて「その接続が学習済みの構文として載るか」を判定する。
    // トークン: [A-Za-z0-9_:] の連なり (vector, std, ::, <T> の名前部分) か
    // 1 文字の記号。空白は捨てる。
    auto code_tokens=[&](const string& text){
        vector<string> out;
        string tok;
        for(char c:text){
            if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c==':'){
                tok+=c; continue; }
            if(!tok.empty()){ out.push_back(tok); tok.clear(); }
            if(c!=' '&&c!='\t'&&c!='\n'&&c!='\r') out.push_back(string(1,c));
        }
        if(!tok.empty()) out.push_back(tok);
        return out;
    };
    auto codeish=[&](const string& t){
        return t.find(';')!=string::npos||t.find('{')!=string::npos
               ||t.find('<')!=string::npos||ja_ratio({{t,""}})<0.08; };
    std::map<string,std::map<string,int>> ctrans_code;   // トークン -> 次トークン
    {
        size_t p=0;
        while(p<body.size()){
            size_t e=body.find('\n',p); if(e==string::npos) e=body.size();
            string line=body.substr(p,e-p); p=e+1;
            if(!codeish(line)) continue;
            auto tks=code_tokens(line);
            for(size_t i=0;i+1<tks.size();i++)
                ctrans_code[tks[i]][tks[i+1]]++;
        }
    }
    // 学習した型を受ける正しい型: types.tsv (型名 \t 構成) を読む先。
    // webfetch で取ったコード解説 (context) から struct / vector<...> を
    // 抽出し、ここに蓄積する
    std::map<string,string> code_types;   // 型名 -> 構成 (テンプレート引数など)
    {   FILE* tf=fopen("types.tsv","rb");
        if(tf){ char line[512];
            while(fgets(line,sizeof(line),tf)){
                char* t=strchr(line,'\t'); if(!t) continue; *t=0;
                char* e=strchr(t+1,'\n'); if(e) *e=0;
                code_types[line]=t+1;
            } fclose(tf); } }

    // ---- 文脈の精査: 「いいことを言っているか」を機械的に判定する ----
    // セグ木 (区間 max) で、その文節から出る最良の遷移の強さを O(log n) で
    // 引き、文脈が主張する遷移と比べる。学習した遷移木に載っていて、しかも
    // 最良筋の半分以上の強さで裏づけられる接続だけ「通る」。文の過半の接続
    // が裏づけられ、文末形も規則に合う文だけを採用し、学習に足す。
    struct SegCtx { int n=1; std::vector<std::pair<int,int>> t;   // (count, idx)
      void build(int m){ n=1; while(n<std::max(1,m)) n<<=1; t.assign(2*n,{0,-1}); }
      void set(int i,int v){ for(t[n+i]={v,i}, i+=n, i>>=1; i>=1; i>>=1) t[i]=std::max(t[2*i],t[2*i+1]); }
      int rmax(int lo,int hi){ int r=0; for(lo+=n,hi+=n; lo<hi; lo>>=1,hi>>=1){ if(lo&1) r=std::max(r,t[lo++].first); if(hi&1) r=std::max(r,t[--hi].first); } return r; } };
    // 文 1 本の「意味のつながり」判定 (既存の精査と同じ 1 本の経路)。
    // 返すのは (裏づけられた接続数, 接続総数)。文脈の精査・構造の試行・
    // 生成文の自己点検が、すべてこの 1 つの判定を呼ぶ (実行器は 1 本)。
    auto judge_sent=[&](const vector<Clause>& s)->std::pair<int,int>{
        std::pair<int,int> r{0,0};
        if(s.size()<2) return r;          // 1 文節は筋の判定ができない
        for(size_t i=0;i+1<s.size();i++){
            int used=0, best=0;
            // 文節ペアがコードなら **別エンジン** (トークン遷移木 + セグ木)
            // で判定する。前文節の末尾トークン → 次文節の先頭トークンの接続
            if(codeish(s[i].text)&&codeish(s[i+1].text)){
                auto t1=code_tokens(s[i].text);
                auto t2=code_tokens(s[i+1].text);
                if(!t1.empty()&&!t2.empty()){
                    auto it=ctrans_code.find(t1.back());
                    if(it!=ctrans_code.end()&&!it->second.empty()){
                        SegCtx sm; sm.build((int)it->second.size());
                        int idx=0;
                        for(const auto& kv:it->second) sm.set(idx++,kv.second);
                        best=sm.rmax(0,(int)it->second.size());
                        auto u=it->second.find(t2.front());
                        used=(u==it->second.end())?0:u->second;
                    }
                }
            }else{
                auto it=ctrans.find(s[i].text);
                if(it!=ctrans.end()&&!it->second.empty()){
                    SegCtx sm; sm.build((int)it->second.size());
                    int idx=0;
                    for(const auto& kv:it->second) sm.set(idx++,kv.second);
                    best=sm.rmax(0,(int)it->second.size());
                    auto u=it->second.find(s[i+1].text);
                    used=(u==it->second.end())?0:u->second;
                }
            }
            r.second++;
            if(used>0 && used*2>=best) r.first++;   // 最良筋の半分以上で裏づけられる接続
        }
        return r;
    };
    std::set<string> accepted_terms;
    // 前回までに採用された語: 既知の語が棄却されたときだけ問題にする
    // (term_expl の読み込み後に埋める)
    std::set<string> accepted_terms_prev;
    for(const auto& ctxrow:contexts){
        const string& term=ctxrow.first;
        auto csents=segment(ctxrow.second);
        int ok_sent=0, all_sent=0;
        vector<vector<Clause>> passed;
        for(const auto& s:csents){
            if(s.size()<2) continue;          // 1 文節は筋の判定ができない
            all_sent++;
            auto j=judge_sent(s);
            bool verdict = j.second>0 && j.first*2>j.second && good_ending(s.back())
                           && ja_ratio(s)>=0.08;   // 日本語の散文だけ (JSON 等は落とす)
            if(verdict){ ok_sent++; passed.push_back(s); }
        }
        bool relates = ctxrow.second.find(term)!=string::npos;   // 語自身が文脈にあるか
        if(relates && ok_sent>0){
            accepted_terms.insert(term);
            for(const auto& s:passed) learn_sent(s);
            std::fprintf(stderr,"[文脈:採用] %s (%d/%d 文が筋通り)\n",term.c_str(),ok_sent,all_sent);
        }else{
            // 機械ログだけに残す (日本語の stderr には出さない)。
            // **新規語の既定棄却は記録しない** — 最初から corpus に載って
            // いない語が棄却されるのは当然なので情報にならない。既知の語
            // (前に採用された語) が棄却されたときだけが「問題の発生」。
            if(accepted_terms_prev.count(term)){
                log_fact("essay","文脈の採用",
                    term+" は corpus の"+jp_uchiwake(all_sent,ok_sent,"文")
                    +"しか繋がらなかったので、この文脈は採用しなかった");
            }
        }
    }

    // ---- 文法構造の試行 (think が patterns.tsv に残した失敗構造を再審する) ----
    // 新しい実行器は作らない。判定は上の judge_sent (文脈の精査と同じ 1 本)、
    // 保存は既存のデータファイル (corpus_chat.txt / log.tsv) への行追加。
    //   合格 (文脈の学習で筋が通るようになった構造) → corpus に残り、
    //     以後その構造で文が書ける。種としても候補に挙がる。
    //   不通 → 「この構造はこう失敗した」と log.tsv に残る (何も消さない)。
    vector<string> pattern_seeds;   // 合格した失敗文 (種として再利用)
    {
        // patterns.tsv の読み (1 レコード = 「失敗_*」で始まる行から次まで。
        // 文は改行を含むのでタブの後ろに続く行もレコードの一部)
        vector<std::pair<string,string>> pats;   // (キー, 文)
        {   string b;
            if(FILE* f=fopen("patterns.tsv","rb")){ char buf[1<<16]; size_t n;
                while((n=fread(buf,1,sizeof(buf),f))>0) b.append(buf,n);
                fclose(f); }
            size_t p=0;
            while(p<b.size()){
                size_t e=b.find('\n',p); if(e==string::npos) e=b.size();
                string line=b.substr(p,e-p);
                if(line.compare(0,7,"失敗_")==0){
                    size_t tb=line.find('\t');
                    string key=(tb==string::npos)?line:line.substr(0,tb);
                    string txt=(tb==string::npos)?"":line.substr(tb+1);
                    // 文は改行を含む: 次の「失敗_」行までをレコードに足す
                    size_t q=e+1;
                    while(q<b.size()){
                        size_t e2=b.find('\n',q); if(e2==string::npos) e2=b.size();
                        string cont=b.substr(q,e2-q);
                        if(cont.compare(0,7,"失敗_")==0) break;
                        txt+='\n'+cont;
                        q=e2+1;
                        if(txt.find("\xE3\x80\x82")!=string::npos) break;   // 文は。で閉じる
                    }
                    pats.push_back({key,txt});
                    p=(q>e+1)?q:e+1;   // 続き行を読んだときは次の「失敗_」行から
                    continue;
                }
                p=e+1;
            }
        }
        // 同じ文の重複は 1 回だけ試す (patterns.tsv には版として残る)
        std::set<string> tried;
        int pass_n=0, fail_n=0;
        for(const auto& pr:pats){
            const string& sent=pr.second;
            if(sent.size()<8||tried.count(sent)) continue;
            tried.insert(sent);
            auto s=segment(sent);
            if(s.empty()) continue;
            auto j=judge_sent(s.back());
            // 判定は**意味が通るか**だけ。文法的な正しさ (文末形・日本語比率)
            // は問わない — 文法が変でも意味が通ればよい。意味の通し方は
            // 接続裏づけ (文節の並びが学習した筋に乗るか) で測る。
            bool pass = j.second>0 && j.first*2>j.second;
            std::fprintf(stderr,"[構造試行] %s 接続=%d/%d : %s\n",
                pass?"合格":"不通",j.first,j.second,
                (sent.size()>30?sent.substr(0,30)+"…":sent).c_str());
            log_fact("essay","構造の試行",
                sent+" という文は"+jp_uchiwake(j.second,j.first,"文節")
                +"しか学習した筋に乗らず、この試行は"
                +(pass?"合格した":"通らなかった"));
            // --- 接続: 構造の文節を学習した遷移と助詞で繋ぎ直す ---
            // 直の遷移が学習に無い隣接文節 (意味が切れている所) は、その文節の
            // 学習済み助詞 (最頻) で受ける。語の並び (構造) は変えない。
            if(!pass && s.back().size()>=2){
                string rebuilt;
                for(size_t ci=0;ci<s.back().size();ci++){
                    rebuilt+=s.back()[ci].text;
                    if(ci+1>=s.back().size()) break;
                    auto it=ctrans.find(s.back()[ci].text);
                    bool linked=it!=ctrans.end()&&it->second.count(s.back()[ci+1].text)>0;
                    string jj=s.back()[ci].joshi;
                    if(!linked){
                        // 隙間は助詞だけでは意味が繋がらないので、遷移木の
                        // 最強筋から「この文節→次の文節」に 1 段で届く橋を
                        // 1 つだけ挟む (語の並びは変えない)。
                        string bridge; int bw=0;
                        if(it!=ctrans.end())
                            for(const auto& kv:it->second){
                                auto it2=ctrans.find(kv.first);
                                if(it2!=ctrans.end()&&it2->second.count(s.back()[ci+1].text)>0
                                   &&kv.second>bw){ bw=kv.second; bridge=kv.first; }
                            }
                        if(!bridge.empty()){
                            auto jt=cjoshi.find(s.back()[ci].text);
                            if(jj.empty()&&jt!=cjoshi.end()&&!jt->second.empty()){
                                int bc=-1;
                                for(const auto& kv:jt->second)
                                    if(kv.second>bc){ bc=kv.second; jj=kv.first; }
                            }
                            rebuilt+=jj+bridge;
                            jj="";
                        }
                    }
                    rebuilt+=jj;
                }
                auto sc=segment(rebuilt);
                auto jc=sc.empty()?std::pair<int,int>{0,0}:judge_sent(sc.back());
                bool jpass=jc.second>0 && jc.first*2>jc.second;
                std::fprintf(stderr,"[構造:接続] %s 接続 %d/%d : %s\n",
                    jpass?"合格":"不通",jc.first,jc.second,
                    (rebuilt.size()>30?rebuilt.substr(0,30)+"…":rebuilt).c_str());
                log_fact("essay","構造の繋ぎ直し",
                    rebuilt+" という文は助詞と橋で繋ぎ直したところ、"
                    +jp_uchiwake(jc.second,jc.first,"文節")+"が学習した筋に乗り、"
                    +(jpass?"合格した":"通らなかった"));
                if(jpass){
                    pass_n++;
                    string corpus;
                    if(FILE* f=fopen("corpus_chat.txt","rb")){ char buf[1<<16]; size_t n;
                        while((n=fread(buf,1,sizeof(buf),f))>0) corpus.append(buf,n);
                        fclose(f); }
                    if(corpus.find(rebuilt)==string::npos){
                        FILE* cf=fopen("corpus_chat.txt","ab");
                        if(cf){ fwrite(rebuilt.data(),1,rebuilt.size(),cf);
                                fputc('\n',cf); fclose(cf); }
                    }
                }
            }
            if(pass){
                pass_n++;
                // corpus にまだ無いときだけ足す (重複行を作らない)
                string corpus;
                if(FILE* f=fopen("corpus_chat.txt","rb")){ char buf[1<<16]; size_t n;
                    while((n=fread(buf,1,sizeof(buf),f))>0) corpus.append(buf,n);
                    fclose(f); }
                if(corpus.find(sent)==string::npos){
                    FILE* cf=fopen("corpus_chat.txt","ab");
                    if(cf){ fwrite(sent.data(),1,sent.size(),cf);
                            fputc('\n',cf); fclose(cf); }
                }
            } else fail_n++;
            // 不通でも種に足す (次の段で**実際に書き直して**、通れば保存する)。
            // 種は 1 文節 (ctrans のキー) なので、失敗文の**文頭の文節**を
            // 構造として渡す。遷移が学習されていれば同じ文頭から文が伸びる。
            {   string seed;
                for(const auto& c:s.back())
                    if(c.text.size()>seed.size()) seed=c.text;   // 最長の文節を構造として使う
                if(seed.empty()) seed=sent;
                if(!seed.empty()) pattern_seeds.push_back(seed);
            }
        }
        std::fprintf(stderr,"[構造試行] 合格 %d / 不通 %d / 試行 %zu\n",
            pass_n,fail_n,pats.size());
    }
    auto t_pre=std::chrono::steady_clock::now();   // 学習+精査+構造試行 まで

    // ---- 型の学習: webfetch で取ったコード解説 (採用された文脈) から ----
    // 型の構成を抜き出し、正しい受取型の表 types.tsv に積む。
    //   std::vector<T[,A]> → 型名=std::vector<T>, 構成=要素 T / アロケータ A
    //   struct X { ... }   → 型名=X, 構成=メンバの並び
    {
        int learned=0;
        for(const auto& ctxrow:contexts){
            if(!accepted_terms.count(ctxrow.first)) continue;
            // 短いログ: どの文脈に型の種が何個あるか (問題の切り分け用)
            {   int hits=0; size_t q=ctxrow.second.find("std::vector<");
                while(q!=string::npos){ hits++; q=ctxrow.second.find("std::vector<",q+1); }
                std::fprintf(stderr,"[型] 走査 %s (種%d)\n",
                    ctxrow.first.c_str(),hits); }
            for(size_t p=ctxrow.second.find("std::vector<");
                p!=string::npos;
                p=ctxrow.second.find("std::vector<",p+1)){
                // 対応する '>' までを取る ("std::vector<" は 12 文字)
                int depth=0; size_t q=p+12;
                for(;q<ctxrow.second.size();q++){
                    if(ctxrow.second[q]=='<') depth++;
                    else if(ctxrow.second[q]=='>'){ if(depth==0) break; depth--; }
                }
                if(q>=ctxrow.second.size()){
                    std::fprintf(stderr,"[型] 閉じ無し (p=%zu)\n",p); continue; }
                string inner=ctxrow.second.substr(p+12,q-p-12);
                size_t comma=inner.find(',');
                string elem=(comma==string::npos)?inner:inner.substr(0,comma);
                string name="std::vector<"+elem+">";
                string why=(comma==string::npos)?"要素="+elem
                    :"要素="+elem+",アロケータ="+inner.substr(comma+1);
                if(!code_types.count(name)){
                    code_types[name]=why;
                    std::fprintf(stderr,"[型] %s (%s)\n",name.c_str(),why.c_str());
                    learned++;
                }
                p=q;
            }
            for(const char* kw:{"struct ","class "}){
                for(size_t p=ctxrow.second.find(kw);
                    p!=string::npos;
                    p=ctxrow.second.find(kw,p+1)){
                    size_t q=p+strlen(kw);
                    string nm;
                    while(q<ctxrow.second.size()&&((isalnum((unsigned char)ctxrow.second[q]))||ctxrow.second[q]=='_'))
                        nm+=ctxrow.second[q++];
                    if(nm.empty()||code_types.count(nm)) continue;
                    // 宣言の本体 { ... } の中の識別子をメンバ候補として残す
                    size_t b=ctxrow.second.find('{',q);
                    if(b==string::npos) continue;
                    int depth=0; size_t e=b;
                    for(;e<ctxrow.second.size();e++){
                        if(ctxrow.second[e]=='{') depth++;
                        else if(ctxrow.second[e]=='}'){ depth--; if(depth==0) break; }
                    }
                    string body=ctxrow.second.substr(b,e-b);
                    string members;
                    for(const auto& tk:code_tokens(body))
                        if(tk.size()>1&&tk.find(':')==string::npos)
                            members+=(members.empty()?"":",")+tk;
                    code_types[nm]=members;
                    std::fprintf(stderr,"[型] %s (メンバ候補=%s)\n",nm.c_str(),members.c_str());
                    learned++;
                }
            }
        }
        if(learned){
            FILE* tf=fopen("types.tsv","ab");
            if(tf){
                for(const auto& kv:code_types)
                    std::fprintf(tf,"%s\t%s\n",kv.first.c_str(),kv.second.c_str());
                fclose(tf);
            }
        }
    }

    // ---- interest: vector 話題から興味対象を scoing (数字/単位/技術語/比較) ----
    std::map<string,string> term_expl;   // 用語 -> 説明 (terms.tsv)
    std::set<string> ctx_terms;          // 文脈の語 (精査を通ったものだけ)。terms.tsv と同じ扱い
    ctx_terms=accepted_terms;
    {   FILE* tf=fopen("terms.tsv","rb");
        if(tf){ string b; char buf[1<<16]; size_t n;
            while((n=fread(buf,1,sizeof(buf),tf))>0) b.append(buf,n);
            fclose(tf);
            size_t p=0;
            while(p<b.size()){
                size_t e=b.find('\n',p); if(e==string::npos) e=b.size();
                string line=b.substr(p,e-p); p=e+1;
                size_t t=line.find('\t'); if(t==string::npos) continue;
                size_t t2=line.find('\t',t+1); term_expl[line.substr(t+1,t2-t-1)]=line.substr(t2+1);
            } } }

    for(const auto& t:term_expl) accepted_terms_prev.insert(t.first);
    auto interest=[&](const Clause& c)->double{
        double s=0;
        if(c.text.find("vector")!=string::npos) s+=3;
        if(c.text.find("bool")!=string::npos) s+=3;
        if(c.text.find("MB")!=string::npos||c.text.find("GB")!=string::npos) s+=2;
        for(char ch:c.text) if((unsigned char)ch>='0'&&(unsigned char)ch<='9') { s+=1; break; }
        for(const string& k:{"メモリ","キャッシュ","帯域","速度","遅い","勝つ","参照","ビット","失敗","要素","アクセス"})
            if(c.text.find(k)!=string::npos) s+=2;
        for(const auto& kv:term_expl)
            if(c.text.find(kv.first)!=string::npos) s+=2;   // 説明できる用語は interest
        for(const auto& t:ctx_terms)
            if(c.text.find(t)!=string::npos) s+=3;          // 文脈で調べた語は interest
        // 日本語の散文を優先 (ひらがなを含み、長すぎない文節)
        { int hira=0; for(size_t i=0;i<c.text.size();){ int l=u8len((unsigned char)c.text[i]); string ch=c.text.substr(i,l); if(ch>="ぁ"&&ch<="ん") hira++; i+=l; }
          if(hira>=2 && c.text.size()<=60) s+=4; }
        if(c.text.size()>=6 && c.text.size()<=40) s+=1;   // 長すぎる見出しは話題にならない
        return s;
    };
    vector<std::pair<double,string>> seeds;
    for(const auto& s:sents){
        for(const auto& c:s){
            double sc=interest(c);
            if(sc>=3) seeds.push_back({sc,c.text});
        }
    }
    // 文法構造の試行で出た失敗文は最優先の種にする (同じ構造で書き直し、
    // 判定を通った構造だけ corpus に残る)
    for(const auto& ps:pattern_seeds) seeds.push_back({99.0,ps});
    std::sort(seeds.begin(),seeds.end(),[](auto&a,auto&b){return a.first>b.first;});

    // ---- 生成: 文節レベルのビーム (文法規則で文を閉じる) ----
    auto best_joshi=[&](const string& k)->string{
        auto it=cjoshi.find(k);
        if(it==cjoshi.end()||it->second.empty()) return "";
        string bj; int bc=-1;
        for(const auto& kv:it->second) if(kv.second>bc){ bc=kv.second; bj=kv.first; }
        return bj; };
    // ○○で=○○にして の書き換え回路 (stable):
    // セグが助詞と決めた位置だけを「で」→「にして」へ置き換える。
    // 語中の「で」(実装で き ない 等) は助詞位置ではないので壊れない。
    // 決定的 (同じ入力に常に同じ出力) で冪等 (「にして」は再度書き換え
    // 対象にならない)。対応は rewrite.tsv で変えられる (既定は で→にして)
    std::map<string,string> joshi_rewrite;
    {   FILE* rf=fopen("rewrite.tsv","rb");
        if(rf){ char line[256];
            while(fgets(line,sizeof(line),rf)){
                char* t=strchr(line,'\t'); if(!t) continue; *t=0;
                char* e=strchr(t+1,'\n'); if(e) *e=0;
                joshi_rewrite[line]=t+1;
            } fclose(rf); }
        if(joshi_rewrite.empty()) joshi_rewrite["で"]="にして"; }
    auto rewrite_joshi=[&](const string& j)->string{
        auto it=joshi_rewrite.find(j);
        return (it==joshi_rewrite.end())?j:it->second; };
    // 動詞っぽい文節か: 末尾が活用語尾 (る/う/く/す/つ/む/ぬ/ぶ/ぐ) か
    // する/ます/ない で終わる。名詞動詞の判定に使う
    auto verbish=[&](const string& t)->bool{
        if(t.size()<3) return false;
        string tail=t.substr(t.size()-3);
        if(tail=="する"||tail=="ます"||tail=="ない"||tail=="れる"||tail=="ける") return true;
        string last=t.substr(t.size()-3);
        for(const char* k:{"る","う","く","す","つ","む","ぬ","ぶ","ぐ"})
            if(last==k) return true;
        return false; };
    // 名詞動詞の間に助詞を入れる強化: 学習した助詞が無く、前が名詞っぽく
    // 次が動詞っぽいなら、既定の助詞「を」を挿入する (挿入位置はセグが
    // 助詞なしと決めたところだけ。既に助詞がある所は触らない)
    auto need_particle=[&](const string& cur,const string& nxt)->bool{
        if(best_joshi(cur)!="") return false;   // 学習済みの助詞がある
        if(verbish(cur)) return false;          // 前が動詞なら名詞ではない
        return verbish(nxt); };
    // 対比・批判を言う文節か (こそすれの接続先の判定)
    auto contrastive=[&](const string& t)->bool{
        for(const char* k:{"不利","批判","逃げ","失敗","遅い"})
            if(t.find(k)!=string::npos) return true;
        return false; };
    // 対比語が文節の**途中**にあるときの位置 (バイト目)。先頭 (0) は除外。
    // 助詞で分割されない文 (「設計失敗する」) も こそすれ を差し挟めるようにする。
    auto contrastive_at=[&](const string& t)->size_t{
        size_t p=string::npos;
        for(const char* k:{"不利","批判","逃げ","失敗","遅い"}){
            size_t q=t.find(k);
            if(q!=string::npos && q>0 && (p==string::npos||q<p)) p=q; }
        return p; };
    auto gen_sentence=[&](const string& seed,int maxcl)->string{
        string cur=seed, out=seed;
        // こそ〜すれ のブロック状態: 「○○こそすれ」の こそ と すれ は
        // 間に文節を挟んで 2 文脈のブロックを作る。ブロックが開いたら、
        // 後続の文節は「ば」以外の補完をせず、次の文脈としてそのまま読む。
        // 「ば」はオプションなので、ブロックの すれ には入れない。
        bool koso=false;
        // 種自身が「すれ」で終わる場合も回路を通す。ただし種が
        // 「こそすれ」を含むときはブロックが開いた状態として続ける。
        if(out.size()>=6 && out.compare(out.size()-6,6,"すれ")==0){
            if(out.size()>=12 && out.compare(out.size()-12,12,"こそすれ")==0) koso=true;
            else out+="ば";
        } else {
            // 種の途中に対比語があるとき (助詞で分割されない文):
            // 「設計失敗する」→「設計こそすれ失敗する」。以降の文脈は
            // 補完せず次の文脈として読む (koso を開けておく)。
            size_t p=contrastive_at(out);
            if(p!=string::npos && p+6<=out.size()
               && out.compare(p,6,"こそすれ")!=0){
                out=out.substr(0,p)+"こそすれ"+out.substr(p);
                koso=true; }
        }
        for(int d=0;d<maxcl;d++){
            auto it=ctrans.find(cur);
            if(it==ctrans.end()||it->second.empty()) break;
            // 次候補: 遷移数上位から選ぶ。最終段は文法規則 (文末形) を満たす候補を優先
            std::pair<int,string> best{-1,""};
            for(const auto& kv:it->second){
                if((unsigned char)kv.first[0]<33) continue;
                bool last=(d+1==maxcl-1);
                int w=kv.second;
                if(last && !good_ending({kv.first,""})) w/=4;   // 文末規則に合わない候補は減点
                if(w>best.first) best={w,kv.first};
            }
            if(best.second.empty()) break;
            string nxt=best.second;
            if(koso){
                // こそ〜すれ ブロックの受節: 補完は「ば」以外できず、
                // ば もオプションなので何も足さず次の文脈として読む。
                // すれで終わっていればここでブロックは閉じる。
                if(nxt.size()>=6 && nxt.compare(nxt.size()-6,6,"すれ")==0) koso=false;
            } else {
                // すれ後にばを入れる構文: 文節末が「すれ」なら「ば」を足して
                // 「すれば」の形にする (条件形。接続の度に安定して入る)。
                if(nxt.size()>=6 && nxt.compare(nxt.size()-6,6,"すれ")==0
                   && !(nxt.size()>=12 && nxt.compare(nxt.size()-12,12,"こそすれ")==0))
                    nxt+="ば";
                string j=rewrite_joshi(best_joshi(cur));
                // こそすれの構文: 「○○こそすれ、本当は…」の対比接続。
                // 名詞文節の後に批判・不利を言う文節が来るとき、助詞の代わりに
                // 「こそすれ」で受ける (「は」など学習済みの助詞があればそちらが優先)。
                // ここでブロックが開く: 以降 すれ まで補完しない。
                size_t cp=contrastive_at(nxt);
                if(j.empty() && !verbish(cur) && contrastive(nxt)){
                    if(cp!=string::npos){
                        // 対比語が文節の途中: 「設計失敗する」→
                        // 「設計こそすれ失敗する」。ブロックはこの文節内で閉じ、
                        // 次の文脈を補完なしで読む。
                        nxt=nxt.substr(0,cp)+"こそすれ"+nxt.substr(cp);
                        koso=true;
                    } else { j="こそすれ"; koso=true; }
                }
                else if(j.empty() && need_particle(cur,nxt)) j="を";
                if(!j.empty() && d+1<maxcl) out+=j;
            }
            out+=nxt;
            cur=best.second;
        }
        return out+"。"; };

    // 論述: interest 上位の種から 6 文
    string essay;
    std::set<string> used;
    int made=0;
    int gen_ok=0, gen_total=0;   // 生成文の接続裏づけの累計 (意味のつながり)
    std::set<string> pattern_set(pattern_seeds.begin(),pattern_seeds.end());
    for(const auto& sp:seeds){
        if(made>=6) break;
        if(used.count(sp.second)) continue;
        used.insert(sp.second);
        string sent=gen_sentence(sp.second,4);
        if(sent.size()>sp.second.size()+2){
            essay+=sent+"\n"; made++;
            // 生成文の自己点検: 意味のつながり (接続裏づけ率) を同じ判定で出す
            auto sg=segment(sent);
            std::pair<int,int> jg{0,0};
            if(!sg.empty()) jg=judge_sent(sg.back());
            int pct=jg.second?(jg.first*100/jg.second):0;
            std::fprintf(stderr,"[意味のつながり] 接続 %d/%d (%d%%): %s\n",
                jg.first,jg.second,pct,
                (sent.size()>28?sent.substr(0,28)+"…":sent).c_str());
            gen_ok+=jg.first; gen_total+=jg.second;
            // patterns.tsv 由来の構造で書いた文が判定を通ったら保存する
            // (通らなければ「こう失敗した」の記録だけが残る)
            if(pattern_set.count(sp.second)){
                bool pass = jg.second>0 && jg.first*2>jg.second;
                std::fprintf(stderr,"[構造:再生成] %s 接続 %d/%d\n",
                    pass?"合格":"不通",jg.first,jg.second);
                log_fact("essay","失敗構造の再生成",
                    sent+" という文を patterns.tsv から再生成したところ、"
                    +jp_uchiwake(jg.second,jg.first,"文節")+"が学習した筋に乗り、"
                    +(pass?"合格した":"通らなかった"));
                if(pass){
                    string corpus;
                    if(FILE* f=fopen("corpus_chat.txt","rb")){ char buf[1<<16]; size_t n;
                        while((n=fread(buf,1,sizeof(buf),f))>0) corpus.append(buf,n);
                        fclose(f); }
                    if(corpus.find(sent)==string::npos){
                        FILE* cf=fopen("corpus_chat.txt","ab");
                        if(cf){ fwrite(sent.data(),1,sent.size(),cf);
                                fputc('\n',cf); fclose(cf); }
                    }
                }
            }
        }
    }
    auto t_gen=std::chrono::steady_clock::now();   // 文の生成 (連鎖の前) まで
    // ---- 連鎖: 事実 -> 有用 -> ここでは -> 批判 -> 判断 (chain.tsv から) ----
    {
        std::map<string,vector<std::pair<string,string>>> groups; // 事実 -> [(役割,文)...]
        std::vector<std::pair<string,string>> rows;               // (役割,文)
        {   FILE* f=fopen("chain.tsv","rb");
            if(f){ string b; char buf[1<<16]; size_t n;
                while((n=fread(buf,1,sizeof(buf),f))>0) b.append(buf,n);
                fclose(f);
                size_t p=0;
                while(p<b.size()){
                    size_t e=b.find('\n',p); if(e==string::npos) e=b.size();
                    string line=b.substr(p,e-p); p=e+1;
                    size_t t1=line.find('\t'); if(t1==string::npos) continue;
                    string role=line.substr(0,t1);
                    size_t t2=line.find('\t',t1+1);
                    string txt = t2==string::npos?line.substr(t1+1):line.substr(t2+1);
                    if(role=="事実") rows.push_back({role,txt});
                    else if(!rows.empty()) rows.push_back({role,txt});
                } } }
        string essay2;
        string open_group;
        for(const auto& r:rows){
            if(r.first=="事実"){ if(!open_group.empty()) essay2+="\n"; essay2+=r.second+"\n"; open_group=r.second; }
            else essay2+="　"+r.second+"\n";
        }
        // ---- 説明フロー: 用語の初出の後に説明を 1 行ずつ挿入 ----
        {
            std::set<string> explained;
            std::map<string,size_t> firstpos;   // 用語 -> 本文での初出位置
            for(const auto& kv:term_expl){
                size_t p=essay2.find(kv.first);
                if(p!=string::npos) firstpos[kv.first]=p;
            }
            // 位置の遅い用語から挿入すれば、位置はずれない
            vector<std::pair<size_t,string>> ins;
            for(const auto& kv:firstpos) ins.push_back({kv.second,kv.first});
            std::sort(ins.begin(),ins.end(),[](auto&a,auto&b){return a.first>b.first;});
            for(const auto& ins_pair:ins){
                const string& term=ins_pair.second;
                if(explained.count(term)) continue;
                explained.insert(term);
                size_t p=ins_pair.first;
                size_t eol=essay2.find('\n',p); if(eol==string::npos) eol=essay2.size();
                // 補足と本文は分けて作り、ラベルなしで本文行の直後に付ける
                // (「※○○とは:」のPrefix は付けない。補足は 1 行で自立させる)
                string note="　"+term_expl[term]+"\n";
                essay2.insert(eol+1,note);
            }
        }
        // ---- 比較の思考: 有利と不利の両論が出たら「結局どっちが有利か」を差し込む ----
        {
            bool con = essay2.find("より不利")!=string::npos;   // トリガは「より不利」のみ
            if(con){
                // 判定は条件ごとに明示する (verdicts.tsv: 条件 TAB 結論)
            string block="\n　どちらが有利かは、場合ごとに決まる:\n";
            FILE* vf=fopen("verdicts.tsv","rb");
            if(vf){ string b; char buf[1<<16]; size_t n;
                while((n=fread(buf,1,sizeof(buf),vf))>0) b.append(buf,n);
                fclose(vf);
                size_t p=0;
                while(p<b.size()){
                    size_t e=b.find('\n',p); if(e==string::npos) e=b.size();
                    string line=b.substr(p,e-p); p=e+1;
                    size_t t=line.find('\t'); if(t==string::npos) continue;
                    block+="　この場合("+line.substr(0,t)+")では、"+line.substr(t+1)+"\n";
                } }
            essay2+=block;
            }
        }
        essay+="\n"+essay2;   // ネット生成の本文を残し、連鎖を後に付ける
    }
    // ---- 段ごとの所要と、生成文の意味のつながりのまとめ (短いログ) ----
    {
        auto ms=[](auto a,auto b){ return (long)std::chrono::duration_cast<std::chrono::milliseconds>(b-a).count(); };
        long pre=ms(t0,t_pre), gen=ms(t_pre,t_gen), all=ms(t0,std::chrono::steady_clock::now());
        int pct=gen_total?(gen_ok*100/gen_total):0;
        std::fprintf(stderr,"[時間] 学習+精査+構造試行=%ldms 生成=%ldms 合計=%ldms\n",pre,gen,all);
        std::fprintf(stderr,"[意味のつながり] 生成文合計 接続 %d/%d (%d%%)\n",gen_ok,gen_total,pct);
        log_fact("essay","essay の所要",
            "essay は学習と精査と構造の試行に"+jp_ms(pre)
            +"、文の生成に"+jp_ms(gen)+"、合計"+jp_ms(all)+"掛かった");
        log_fact("essay","essay の生成文の意味のつながり",
            "essay が生成した"+jp_uchiwake(gen_total,gen_ok,"文")+" ("
            +std::to_string(pct)+"%) が学習した筋に乗った");
    }
    printf("%s\n",essay.c_str());
    FILE* ef=fopen("essay.txt","wb");
    if(ef){ fwrite(essay.data(),1,essay.size(),ef); fclose(ef); }

    // ---- 次に調べる語を**自分で**指定する (queries.tsv を上書き) ----
    // interest 上位の種のうち、まだ説明 (terms.tsv) も文脈 (精査通過) も
    // 持たない語を 3 つ選んで書く。webfetch がこのファイルを読み、
    // 既に context.tsv にある語は webfetch 側で飛ばされる。
    // 検索語は人ではなく essay の interest が決める (自律の 1 歩)。
    {
        std::set<string> known=ctx_terms;
        for(const auto& kv:term_expl) known.insert(kv.first);
        int nq=0;
        FILE* qf=fopen("queries.tsv","wb");
        if(qf){
            for(const auto& sp:seeds){
                if(nq>=3) break;
                const string& t=sp.second;
                if(t.size()<4||t.size()>40) continue;      // 語として短すぎ/長すぎ
                if(known.count(t)) continue;
                bool ascii_only=true;
                for(unsigned char ch:t)
                    if(ch>=0x80){ ascii_only=false; break; }
                if(ascii_only) continue;                   // 日本語の語だけ
                std::fprintf(qf,"%s\n",hex_encode(t).c_str());
                known.insert(t);
                nq++;
            }
            fclose(qf);
            std::fprintf(stderr,"[次語] %d 件を queries.tsv に自分で指定した\n",nq);
        }
    }
    emit_an("requirements.txt");
    return 0;
}
