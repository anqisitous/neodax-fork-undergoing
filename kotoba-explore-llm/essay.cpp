// essay.cpp — 単体の論述生成器。vibe なしで 1 回のコンパイルで回る。
// 構成: fetch(キャッシュ付き) → 助詞セグ(助詞保持) → 文法規則学習(文末形/助詞接続)
//       → 文節遷移の探索木 → interest スコアで種を選び → ビームで文を閉じる。
#include <arpa/inet.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "logfmt.hpp"
#include "hexio.hpp"
#include "chain.hpp"
#include "chain_layers.hpp"
#include "kotoba_ring.hpp"
#include "mixed_reading.hpp"
#include "essay_categories.hpp"



using std::string;

// ---- 速い道: 意味のつながりから直接組む (テキトー読み込ませ) ----
// connections.tsv (鎖の隣接語ペア) と hinshi.tsv (品詞の表) があれば、
// 全文の学習を飛ばして、修飾→動名詞→動詞 の順で文を 1 つ組んで出す。
// 戻り値: 1 = 組めた (本文の学習を飛ばしてよい), 0 = 表がない (従来の道)
static bool junk_word(const string& w){
    if(w.empty()) return true;
    /* 1 字の断片は語ではない: ASCII は 2 字未満、日本語は 1 字 (3 バイト) */
    if((unsigned char)w[0]<0x80) { if(w.size()<2) return true; }
    else if(w.size()<=3) return true;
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
    std::vector<std::pair<string,string>> pairs;   /* フィルタ済みの対 (ring の入力) */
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
        // 数字だけの列は文にならない (語として数えない)
        auto numeric=[](const string& w){
            if(w.empty()) return false;
            for(char c:w) if(!(c>='0'&&c<='9')) return false;
            return true;
        };
        if(numeric(a)||numeric(b)) continue;
        next[a].push_back(b); pairs.push_back({a,b}); npairs++;
    }
    fclose(kf);
    if(npairs==0) return 0;
    // 文を組む: 品詞で 修飾→動名詞→動詞 を決められたら決める。
    // 表に語が 1 つも載らなかったら (辞書なしでは語の品詞は判定不可能 → fix 境界)、
    // 鎖をそのまま 2〜3 語で出す (テキトー読み込ませ — 止めるより速い)
    // 出力に == は書かない。== は鎖の内部表現 (chain.hpp) で、読む側の
    // 形。essay が出すのは文の構造そのまま — 語を並べて 1 文にする。
    auto role=[](const std::map<string,string>& pos,const string& w)->string{
        auto it=pos.find(w); return it==pos.end()?string(""):it->second;
    };
    auto step=[&](const string& w)->string{
        auto it=next.find(w); if(it==next.end()) return string("");
        for(const auto& c:it->second) if(!junk_word(c)&&c!=w) return c;
        return string("");
    };
    // ring (annulus): つながりを辿って行き来できる語の塊。大きい塊の語を先に書く
    // (塊の中の語は同じ話題なので、続けて文にすると読みやすい)
    const kotoba_ring::Rings rings=kotoba_ring::compute(pairs);
    std::vector<string> heads;
    for(const auto& kv:next) heads.push_back(kv.first);
    std::stable_sort(heads.begin(),heads.end(),[&](const string& x,const string& y){
        const int rx=rings.ring_of.count(x)?rings.ring_of.at(x):-1;
        const int ry=rings.ring_of.count(y)?rings.ring_of.at(y):-1;
        const int sx=rings.size_of.count(rx)?rings.size_of.at(rx):0;
        const int sy=rings.size_of.count(ry)?rings.size_of.at(ry):0;
        if(sx!=sy) return sx>sy;          /* 大きい ring が先 */
        return rx<ry;                     /* 同じ大きさなら ring の番号順 */
    });
    std::fprintf(stderr,"[リング] 語 %zu 個を %d 個の ring に分けた (最大 %d 語)\n",
        rings.ring_of.size(),rings.count,
        rings.size_of.empty()?0:std::max_element(rings.size_of.begin(),rings.size_of.end(),
            [](const std::pair<const int,int>& a,const std::pair<const int,int>& b){return a.second<b.second;})->second);
    FILE* f=fopen("quick_essay.txt","wb");
    int made=0;
    for(const string& head:heads){
        if(junk_word(head)) continue;
        string sent=head;
        string w=head;
        int steps=0;
        // 最長 3 段辿る (鎖の構造を文に落とす。区切りは入れない)
        for(int h=0;h<2;h++){
            string c=step(w);
            if(c.empty()) break;
            sent+=c; w=c; steps++;
            string rc=role(pos,c);
            if(rc=="動詞") break;             // 動詞で止める
            if(rc=="動名詞"){                  // 動名詞の次は動詞を優先して探す
                auto it=next.find(c);
                if(it!=next.end()){
                    for(const auto& d:it->second)
                        if(!junk_word(d)&&d!=c){ sent+=d; steps++; break; }
                }
                break;
            }
        }
        if(steps==0) continue;  // 1 語だけの文は出さない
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

// ---- C++ を日本語に翻訳するフロー (essay 生成とは別の道) ----
// コードの日本語コメントをそのまま (一字一句) 説明として出し、
// --verbatim があれば直後のコード行も一字一句で付ける。
// 見出しは付けない。かっこ <> も使わない。出力は explain.txt。
static int explain_code(int argc,char**argv){
    const char* path=argv[2];
    bool verbatim=false; int maxlines=1000000;
    for(int i=3;i<argc;i++){
        if(std::strcmp(argv[i],"--verbatim")==0) verbatim=true;
        else maxlines=std::atoi(argv[i]);
    }
    FILE* f=fopen(path,"rb");
    if(!f){ std::fprintf(stderr,"explain: %s を開けない\n",path); return 1; }
    FILE* of=fopen("explain.txt","wb");
    if(!of){ fclose(f); std::fprintf(stderr,"explain: explain.txt を書けない\n"); return 1; }
    std::string b; char buf[1<<16]; size_t n;
    while((n=fread(buf,1,sizeof(buf),f))>0) b.append(buf,n);
    fclose(f);
    // 行に分ける
    std::vector<std::string> lines; size_t p=0;
    while(p<b.size()){
        size_t e=b.find('\n',p); if(e==std::string::npos) e=b.size();
        std::string l=b.substr(p,e-p);
        while(!l.empty()&&(l.back()=='\r')) l.pop_back();
        lines.push_back(l); p=e+1;
        if((int)lines.size()>=maxlines) break;
    }
    int blocks=0;
    for(size_t i=0;i<lines.size();i++){
        const std::string& l=lines[i];
        // 日本語コメントの連なりを 1 かたまりとして拾う
        if(l.size()>2&&l[0]=='/'&&l[1]=='/'){
            std::string text; size_t first=i;
            bool jp=false;
            while(i<lines.size()&&lines[i].size()>1&&lines[i][0]=='/'&&lines[i][1]=='/'){
                std::string c=lines[i].substr(2);
                if(!c.empty()&&c[0]==' ') c.erase(0,1);
                for(unsigned char ch:c) if(ch>=0x80){ jp=true; break; }
                if(!text.empty()) text+=" ";
                text+=c; i++;
            }
            if(!jp||text.empty()) continue;
            // 説明面は密な日本語にする。記号の飾り (—、*、---- の帯) は
            // 翻訳に載せない。コード引用 (--verbatim) は一字そのまま。
            {
                std::string out2;
                int dashes=0;
                for(size_t bi=0;bi<text.size();){
                    unsigned char c=(unsigned char)text[bi];
                    // — (U+2014, 3 バイト) は読み飛ばす
                    if(c==0xE2&&bi+2<text.size()&&(unsigned char)text[bi+1]==0x80&&(unsigned char)text[bi+2]==0x94){ bi+=3; continue; }
                    if(c=='*'){ bi++; continue; }
                    if(c=='-'){ dashes++; bi++; continue; }
                    if(dashes>0){
                        if(dashes<4) for(int k=0;k<dashes;k++) out2+='-';  // 短い - は残す
                        dashes=0;   // 帯 (4 以上) は捨てる
                    }
                    out2+=(char)c; bi++;
                }
                if(dashes>0&&dashes<4) for(int k=0;k<dashes;k++) out2+='-';
                // 二重空白を 1 つに畳む
                std::string dense;
                bool sp=false;
                for(char ch:out2){
                    if(ch==' '){ if(!sp){ dense+=ch; sp=true; } continue; }
                    sp=false; dense+=ch;
                }
                text=dense;
            }
            // 説明面には山かっこを書かない (マークアップの残り。コード引用は一字そのまま)
            text.erase(std::remove(text.begin(),text.end(),'<'),text.end());
            text.erase(std::remove(text.begin(),text.end(),'>'),text.end());
            std::fprintf(of,"%s  (参照 %s:%zu)\n",text.c_str(),path,first+1);
            if(verbatim){
                // 直後の空行を飛ばし、最初のコード行を一字そのまま付ける
                size_t j=i;
                while(j<lines.size()&&lines[j].empty()) j++;
                if(j<lines.size()&&!lines[j].empty()&&lines[j][0]!='/')
                    std::fprintf(of,"    %s\n",lines[j].c_str());
                i=j-1;
            }
            blocks++;
        }
    }
    fclose(of);
    log_fact("essay","コードの翻訳",std::string(path)+" の日本語コメント "+std::to_string(blocks)
        +" かたまりを explain.txt に翻訳した"
        +std::string(verbatim?" (コードも一字そのまま付けた)":""));
    std::fprintf(stderr,"[翻訳] %s: コメント %d かたまり → explain.txt\n",path,blocks);
    return 0;
}

// ---- 制御文の正確な翻訳と、構造だけからの解説 (コメントは含めない) ----
// while/for/if/return などを 1 文ずつ日本語に訳し、直下に関数名・入れ子の
// 深さ・条件が使っている操作から組んだ解説を付ける。出力は translate.txt。
static int translate_flow(const char* path,int maxlines){
    FILE* f=fopen(path,"rb");
    if(!f){ std::fprintf(stderr,"translate: %s を開けない\n",path); return 1; }
    std::string b; char buf[1<<16]; size_t n;
    while((n=fread(buf,1,sizeof(buf),f))>0) b.append(buf,n);
    fclose(f);
    std::vector<std::string> lines; size_t p=0;
    while(p<b.size()){
        size_t e=b.find('\n',p); if(e==std::string::npos) e=b.size();
        std::string l=b.substr(p,e-p);
        while(!l.empty()&&l.back()=='\r') l.pop_back();
        lines.push_back(l); p=e+1;
        if((int)lines.size()>=maxlines) break;
    }
    FILE* of=fopen("translate.txt","wb");
    if(!of){ std::fprintf(stderr,"translate: translate.txt を書けない\n"); return 1; }
    // 条件の中の操作語から解説を組む (語と日本語の対応はこの表 1 か所)
    struct Op{ const char* key; const char* ja; };
    static const Op ops[]={
        {"find","位置の探索"},{"rfind","後方からの探索"},{"empty","空かどうかの判定"},
        {"size","大きさの比較"},{"substr","部分列の切り出し"},{"erase","取り除き"},
        {"push_back","末尾への追加"},{"fopen","ファイルを開く"},{"fgets","1 行ずつの読み取り"},
        {"fclose","閉じる"},{"atoi","数値への変換"},{"strcmp","文字列の比較"},
        {"fetch","取得"},{"hex","16 進の変換"},
        {"is_ascii","ASCII 語かの判定"},{"is_joshi","助詞かの判定"},
        {nullptr,nullptr}};
    auto trim=[&](std::string s){
        size_t a=s.find_first_not_of(" \t");
        if(a==std::string::npos) return std::string();
        size_t z=s.find_last_not_of(" \t");
        return s.substr(a,z-a+1);
    };
    // 演算子の読み (条件に現れた順で解説に載せる。長いものから照合する)
    static const Op syms[]={
        {"<<","ビットの左ずらし"},{">>","ビットの右ずらし"},
        {"<=","以下かの比較"},{">=","以上かの比較"},
        {"==","等しいかの判定"},{"!=","異なるかの判定"},
        {"&&","二つの条件が両方整うこと"},{"||","どちらかが整うこと"},
        {"&","ビットごとの論理積"},{"|","ビットごとの論理和"},
        {"?","三つ並びの場合分け"},
        {"<","小さいかの比較"},{">","大きいかの比較"},
        {"+","足し算"},{"-","引き算"},{"%","割った余り"},
        {nullptr,nullptr}};
    std::string cur_func;
    int depth=0, made=0;
    for(size_t i=0;i<lines.size();i++){
        const std::string raw=lines[i];
        // 括弧の深さ (入れ子の判定に使う)
        for(char ch:raw){ if(ch=='{'||ch=='(') depth++; if(ch=='}'||ch==')') depth--; }
        // 関数の頭 (static か返値型で始まり括弧で閉じる行) を覚える
        std::string t=trim(raw);
        if(t.rfind("static ",0)==0||t.rfind("std::",0)==0||t.rfind("string ",0)==0
           ||t.rfind("int ",0)==0||t.rfind("bool ",0)==0||t.rfind("void ",0)==0){
            size_t lp=t.find('(');
            if(lp!=std::string::npos&&t.find(';',lp)==std::string::npos){
                cur_func=trim(t.substr(0,lp));
                // 説明には名前だけで足りる (修飾は落とす)
                if(cur_func.rfind("static ",0)==0) cur_func=cur_func.substr(7);
            }
        }
        // 制御文を訳す
        std::string ja;
        const char* kw=nullptr;
        auto has=[&](const char* k){ return t.rfind(k,0)==0; };
        if(has("while(")||has("while (")){ kw="while"; ja="の間、以下を繰り返す"; }
        else if(has("for(")||has("for (")){ kw="for"; ja="の範囲を 1 個ずつ辿って繰り返す"; }
        else if(has("if(")||has("if (")){ kw="if"; ja="の条件を満たすときだけ進む"; }
        else if(has("else if(")||has("else if (")){ kw=nullptr; ja="の条件なら次の分岐へ進む"; }
        else if(t=="else{"||t=="else {"||t=="else"){ ja="どの条件も満たさなければこちらへ進む"; }
        else if(has("return ")){ kw="return"; ja="を返してこの関数を終える"; }
        else if(has("break")){ ja="ここで繰り返しを抜ける"; }
        else if(has("continue")){ ja="残りを飛ばして次の周回へ進む"; }
        if(ja.empty()) continue;
        // 条件 (括弧の内側) は一字そのまま使う
        std::string cond;
        if(kw&&std::string(kw)=="return"){
            // return は括弧でなく式そのもの (文末の ; の前まで)
            std::string e=t.substr(6);
            if(!e.empty()&&e.back()==';') e.pop_back();
            cond=trim(e);
        }
        else if(kw){
            size_t a=t.find('(');
            if(a!=std::string::npos){
                int d=0; size_t k=a;
                for(;k<t.size();k++){
                    if(t[k]=='(') d++;
                    else if(t[k]==')'){ d--; if(d==0) break; }
                }
                cond=(k>t.size())?t.substr(a+1):t.substr(a+1,k-a-1);
            }
        } else if(kw==nullptr&&(has("else if"))){
            size_t a=t.find('(');
            if(a!=std::string::npos){
                int d=0; size_t k=a;
                for(;k<t.size();k++){
                    if(t[k]=='(') d++;
                    else if(t[k]==')'){ d--; if(d==0) break; }
                }
                cond=t.substr(a+1,k-a-1);
            }
        }
        std::fprintf(of,"%s%s (%s:%zu)\n",cond.empty()?"":(cond+" ").c_str(),
            ja.c_str(),path,i+1);
        // 解説: 関数名・入れ子・条件が使う操作だけから組む (コメントは読まない)
        std::string expl="　関数 "+cur_func+" の中。";
        if(depth>2) expl+="入れ子の深さ "+std::to_string(depth/2)+" にある。";
        std::string used;
        for(int oi=0;ops[oi].key!=nullptr;oi++){
            if(cond.find(ops[oi].key)!=std::string::npos){
                if(!used.empty()) used+="と";
                used+=ops[oi].ja;
            }
        }
        for(int oi=0;syms[oi].key!=nullptr;oi++){
            // ! は != と区別する (等しいかの判定と一緒には訳さない)
            if(std::string(syms[oi].key)=="!"&&cond.find("!=")!=std::string::npos) continue;
            if(cond.find(syms[oi].key)!=std::string::npos){
                if(!used.empty()) used+="と";
                used+=syms[oi].ja;
            }
        }
        // 範囲 for: 列の中身を順に辿る形
        if(kw&&std::string(kw)=="for"&&cond.find(':')!=std::string::npos){
            size_t cl=cond.find(':');
            used="列 "+trim(cond.substr(0,cl))+" の中身を先頭から 1 個ずつ";
        }
        // 単独の名前の真偽 (f / loaded / prev_exit など)
        else if(cond.find('(')==std::string::npos
            &&cond.find_first_of("<>=!&|?:+- ")==std::string::npos&&!cond.empty()){
            used="名前 "+cond+" が 0 でないこと (続けてよい印)";
        }
        // 先頭の ! は否定 (名前が 0 のとき、つまりまだ整っていないとき)
        if(used.empty()&&cond.size()>1&&cond[0]=='!')
            used="名前 "+cond.substr(1)+" が 0 であること (まだ整っていない印)";
        if(!used.empty()) expl+="条件は"+used+"に使っている。";
        else if(cond.empty()) expl+="条件はなく、来るたびに実行される。";
        else expl+="条件は値のそのままの比較で決まる。";
        std::fprintf(of,"%s\n",expl.c_str());
        made++;
    }
    fclose(of);
    log_fact("essay","制御文の翻訳",std::string(path)+" の制御文 "
        +std::to_string(made)+" 本を translate.txt に訳し、構造からの解説を付けた");
    std::fprintf(stderr,"[翻訳] 制御文 %d 本 → translate.txt\n",made);
    return 0;
}

// ---- 別フロー: 日本語 → cpp。表 (jp2cpp.tsv) を読んで訳すだけの解釈器。 ----
// 1 行 = 種 \t 日本語の型 \t cppの型 \t (備考)。日本語の型の @1… が穴で、
// cppの型の $1… が同じ番号の穴を受け取る。新しい訳し方の追加は行を足すだけ。
struct JpRow { string kind, jp, cpp; };

static std::vector<JpRow> jp2cpp_rows;

static void jp2cpp_load(){
    jp2cpp_rows.clear();   // 巡の中で何度読んでも行が積み重ならないように
    FILE* f=fopen("jp2cpp.tsv","rb");
    if(!f) return;
    char b[1<<12];
    while(std::fgets(b,sizeof(b),f)){
        string line=b; while(!line.empty()&&(line.back()=='\n'||line.back()=='\r')) line.pop_back();
        size_t t1=line.find('\t'); if(t1==string::npos) continue;
        size_t t2=line.find('\t',t1+1); if(t2==string::npos) continue;
        jp2cpp_rows.push_back({line.substr(0,t1),line.substr(t1+1,t2-t1-1),line.substr(t2+1)});
    }
    fclose(f);
}

// 括の記法: { は内側にもう 1 重の括を開き (対応する ) が 1 個増える)、
// } の連なりは空の組を入れ子に重ねる (() / (()) / ((())) …)。
// ({x) は ((x))、(}x) は (()x)、(}}x) は ((())x) に開く。数を増やすと線形に重なる。
static string jp_braces(const string& s){
    string o; int open=0;   // まだ閉じていない { の数
    for(size_t i=0;i<s.size();){
        char c=s[i];
        if(c=='{'){ o+='('; open++; i++; continue; }
        if(c=='}'){
            int n=0;
            while(i<s.size()&&s[i]=='}'){ n++; i++; }
            o.append((size_t)n,'('); o.append((size_t)n,')');
            continue;
        }
        if(c==')'&&open>0){ o.append((size_t)open+1,')'); open=0; i++; continue; }
        o+=c; i++;
    }
    o.append((size_t)open,'(');   // 閉じの無い { はそのまま括を開けた形で残す
    return o;
}

// 通常の () ネストを意味解釈せず、そのままインデントで整形する。
static string nest_trim(const string& s){
    size_t b=0,e=s.size();
    while(b<e&&(s[b]==' '||s[b]=='\t'||s[b]=='\r')) b++;
    while(e>b&&(s[e-1]==' '||s[e-1]=='\t'||s[e-1]=='\r')) e--;
    return s.substr(b,e-b);
}

static bool nest_format_line(const string& input,string& out,string& error){
    out.clear();
    int depth=0;
    string cur;
    auto flush=[&]{
        string t=nest_trim(cur);
        if(!t.empty()){
            out.append((size_t)depth*2,' ');
            out+=t; out+='\n';
        }
        cur.clear();
    };
    for(char c:input){
        if(c=='('){
            if(!nest_trim(cur).empty()) cur+='(';
            else{
                cur.clear();
                cur.append((size_t)depth*2,' '); cur+='(';
            }
            flush();
            depth++;
        }else if(c==')'){
            if(depth==0){ error="余分な ) です"; return false; }
            flush();
            depth--;
            cur.append((size_t)depth*2,' '); cur+=')'; flush();
        }else cur+=c;
    }
    flush();
    if(depth!=0){ error=std::to_string(depth)+" 個の ( が閉じていません"; return false; }
    return true;
}

static int nest_flow(const string& text){
    if(text.empty()) return 0;
    size_t p=0;
    int line_no=0,rc=0;
    while(true){
        size_t e=text.find('\n',p);
        string line=text.substr(p,e==string::npos?text.size():e-p);
        if(!line.empty()&&line.back()=='\r') line.pop_back();
        line_no++;
        if(line.empty()) std::printf("\n");
        else{
            string formatted,error;
            if(!nest_format_line(line,formatted,error)){
                std::fprintf(stderr,"nest: %d 行目: %s\n",line_no,error.c_str());
                rc=1;
            }else std::fputs(formatted.c_str(),stdout);
        }
        if(e==string::npos||e+1>=text.size()) break;
        p=e+1;
    }
    return rc;
}

// @ は記号 (穴の印)。読み方はスペースを無視する (「@2 とする」も「@2とする」も同じ)。
static string jp_nospace(const string& s){
    string o;
    for(char c:s) if(c!=' '&&c!='\t') o+=c;
    return o;
}

// 日本語の型を @n で分ける。返すのは (リテラルと穴の列)。穴は -1 を先頭に置いた形で示す。
struct JpTok { int slot; string lit; };   // slot>=0 なら穴の直前のリテラル、slot=-1 ならただのリテラル
static std::vector<JpTok> jp_tokens(const string& tpl0){
    string tpl=jp_braces(tpl0);   // 括の記法を開いてから読む
    std::vector<JpTok> out; string cur;
    size_t i=0;
    while(i<tpl.size()){
        if(tpl[i]=='@'&&i+1<tpl.size()&&tpl[i+1]>='1'&&tpl[i+1]<='9'){
            if(!cur.empty()){ out.push_back({-1,jp_nospace(cur)}); cur.clear(); }
            out.push_back({tpl[i+1]-'0',""}); i+=2;
        } else { cur+=tpl[i]; i++; }
    }
    if(!cur.empty()) out.push_back({-1,jp_nospace(cur)});
    return out;
}

// 型に文を当てる。穴の列を out_slots に入れ、当たれば 1。
static bool jp_match(const std::vector<JpTok>& toks,const string& line0,std::vector<string>& slots){
    string line=jp_nospace(jp_braces(line0));   // 読み方はスペースを無視する
    size_t pos=0; slots.clear();
    for(size_t i=0;i<toks.size();i++){
        if(toks[i].slot>=0){
            // 直前のリテラルは済み。この穴は次のリテラル (か行末) まで
            size_t nxt=(i+1<toks.size())?line.find(toks[i+1].lit,pos):string::npos;
            if(nxt==string::npos){
                if(i+1<toks.size()) return false;
                slots.push_back(line.substr(pos)); return true;
            }
            slots.push_back(line.substr(pos,nxt-pos)); pos=nxt;
        } else {
            if(line.compare(pos,toks[i].lit.size(),toks[i].lit)!=0) return false;
            pos+=toks[i].lit.size();
        }
    }
    return pos==line.size();
}

// 型の列を t の start から当て、行末まで消費できたら穴を out_slots に入れ 1。
static bool jp_match_from(const std::vector<JpTok>& toks,const string& t0,size_t start,std::vector<string>& slots){
    string t=jp_nospace(jp_braces(t0));   // 読み方はスペースを無視する
    size_t pos=start; slots.clear();
    for(size_t i=0;i<toks.size();i++){
        if(toks[i].slot>=0){
            size_t nxt=(i+1<toks.size())?t.find(toks[i+1].lit,pos):t.size();
            if(i+1<toks.size()&&nxt==string::npos) return false;
            slots.push_back(t.substr(pos,nxt-pos)); pos=nxt;
        } else {
            if(t.compare(pos,toks[i].lit.size(),toks[i].lit)!=0) return false;
            pos+=toks[i].lit.size();
        }
    }
    return pos==t.size();
}

static string jp_name(const string& w){
    for(auto&r:jp2cpp_rows) if(r.kind=="名"&&r.jp==w) return r.cpp;
    return w;
}

static string jp_expr(const string& s,int depth);

// cppの型の $n を訳した穴で置き換える
static string jp_fill(string cpp,const std::vector<string>& slots,int depth){
    for(size_t k=0;k<slots.size();k++){
        string from="$"+std::to_string(k+1), to=jp_expr(slots[k],depth+1);
        size_t p;
        while((p=cpp.find(from))!=string::npos) cpp.replace(p,from.size(),to);
    }
    return cpp;
}

// 穴の中身を cpp へ。句の型をどこからでも当て (行全体を消費する当て方だけ)、
// 当たらなければ名前の写し。
static string jp_expr(const string& s,int depth){
    if(depth>16||s.empty()) return s;
    string t=s;
    // 全角空白 (E3 80 80) と半角空白を落とす
    auto is_sp=[&](const string& s)->bool{
        if(s.empty()) return false;
        if(s[0]==' ') return true;
        return s.size()>=3&&(unsigned char)s[0]==0xE3&&(unsigned char)s[1]==0x80&&(unsigned char)s[2]==0x80;
    };
    while(!t.empty()&&is_sp(t)) t.erase(t.begin());
    while(!t.empty()&&is_sp(t)) t.pop_back();
    t=jp_nospace(t);   // 読み方はスペースを無視する
    if(t.empty()) return t;
    for(auto&r:jp2cpp_rows){
        if(r.kind!="句") continue;
        auto toks=jp_tokens(r.jp);
        std::vector<string> sl;
        for(size_t start=0;start<=t.size();start++)
            if(jp_match_from(toks,t,start,sl)) return jp_fill(r.cpp,sl,depth);
    }
    return jp_name(t);
}

// わからない文を terms.tsv の語で引いて queries.tsv (hex 1 列) に繋ぐ。
// 次の webfetch の巡が reference_sites.tsv (cpprefjp など) で文法を取り、
// context.tsv に落とす。既にある語は繋がない (同じ巡で 2 度調べさせない)。
static void jp_ask_lookup(const string& line,const char* why){
    // 語の抽出: terms.tsv の用語で行に載る最長の語。載らなければ行の先頭の 1 語
    string term;
    {   FILE* tf=fopen("terms.tsv","rb");
        if(tf){ char tb[1<<12];
            while(std::fgets(tb,sizeof(tb),tf)){
                string row=tb; size_t t1=row.find('\t'); if(t1==string::npos) continue;
                size_t t2=row.find('\t',t1+1); if(t2==string::npos) continue;
                string w=row.substr(t1+1,t2-t1-1);
                if(w.size()>term.size()&&line.find(w)!=string::npos) term=w;
            } fclose(tf); } }
    if(term.empty()){
        size_t s=line.find_first_not_of(" 　");
        size_t e=line.find(' ',s==string::npos?0:s);
        term=(s==string::npos)?line.substr(0,8):line.substr(s,(e==string::npos?line.size():e)-s);
    }
    string hex; for(unsigned char c:term) hex+="0123456789ABCDEF"[c>>4&15], hex+="0123456789ABCDEF"[c&15];
    // 既にある語は繋がない
    {   FILE* qf=fopen("queries.tsv","rb");
        if(qf){ char qb[1<<10]; bool have=false;
            while(std::fgets(qb,sizeof(qb),qf)){
                string q=qb; while(!q.empty()&&(q.back()=='\n'||q.back()=='\r')) q.pop_back();
                if(q==hex){ have=true; break; } }
            fclose(qf); if(have) return; } }
    FILE* qf=fopen("queries.tsv","ab");
    if(qf){ std::fprintf(qf,"%s\n",hex.c_str()); fclose(qf);
        log_fact("essay","文法を調べる",string(why)+" の不通から語 "+term+" を queries.tsv に繋いだ (次の webfetch が cpprefjp で引く)");
        std::fprintf(stderr,"[調べる] %s を queries.tsv に繋いだ (%s)\n",term.c_str(),why); }
}

static int to_cpp_flow(const char* path){
    jp2cpp_load();
    if(jp2cpp_rows.empty()){ std::fprintf(stderr,"to-cpp: jp2cpp.tsv がない\n"); return 1; }
    FILE* f=fopen(path,"rb");
    if(!f){ std::fprintf(stderr,"to-cpp: %s を開けない\n",path); return 1; }
    std::ofstream out("to_cpp.cpp");
    out<<"// generated by essay --to-cpp (表: jp2cpp.tsv)\n#include <iostream>\n#include <cstddef>\n#include <vector>\n\nint main(){\n";
    std::vector<string> decls, used_names;
    int made=0, miss=0, depth=0;
    char b[1<<12];
    while(std::fgets(b,sizeof(b),f)){
        string line=b; while(!line.empty()&&(line.back()=='\n'||line.back()=='\r')) line.pop_back();
        // コメント (# と //) と空行は読み飛ばす
        if(line.empty()||line[0]=='#') continue;
        if(line.size()>1&&line[0]=='/'&&line[1]=='/') continue;
        bool hit=false; int delta=0;
        for(auto&r:jp2cpp_rows){
            if(r.kind!="文") continue;
            auto toks=jp_tokens(r.jp);
            std::vector<string> sl;
            if(!jp_match(toks,line,sl)) continue;
            string cpp=r.cpp;
            // 備考 (第 4 列) は r.cpp の末尾に附いてくる (\t+1 / \t-1)。深さの増減。置換の前に剥がす
            size_t tab=r.cpp.rfind('\t');
            if(tab!=string::npos){
                string hint=r.cpp.substr(tab+1);
                if(hint=="+1"){ cpp=r.cpp.substr(0,tab); delta=+1; }
                else if(hint=="-1"){ cpp=r.cpp.substr(0,tab); delta=-1; }
            }
            for(size_t k=0;k<sl.size();k++){
                string from="$"+std::to_string(k+1), to=jp_expr(sl[k],0);
                size_t p;
                while((p=cpp.find(from))!=string::npos) cpp.replace(p,from.size(),to);
            }
            if(delta<0) depth+=delta;
            for(int d=0;d<depth*2;d++) out<<' ';
            out<<cpp<<"\n";
            if(delta>0) depth+=delta;
            hit=true; made++;
            // 名前を集める (宣言を出すため)
            for(auto&row:jp2cpp_rows) if(row.kind=="名"&&cpp.find(row.cpp)!=string::npos)
                used_names.push_back(row.jp);
            break;
        }
        if(!hit){ miss++; jp_ask_lookup(line,essay_categories::explore.data());
            log_fact("essay","日本語の翻訳","不通 "+line);
            std::fprintf(stderr,"[to-cpp] 不通: %s\n",line.c_str()); out<<"// ? "<<line<<"\n"; }
    }
    fclose(f);
    // 使った名前の宣言を文の前に置く
    std::set<string> done;
    std::ofstream pre("to_cpp_decls.txt");
    for(auto&r:jp2cpp_rows){
        if(r.kind!="decl") continue;
        if(!done.insert(r.jp).second) continue;
        bool use=false;
        for(auto&n:used_names) if(n==r.jp){ use=true; break; }
        if(use) pre<<r.cpp<<"\n";
    }
    pre.close();
    out<<"    return 0;\n}\n";
    out.close();
    // 宣言を main の先頭に差し込む
    { std::ifstream in1("to_cpp.cpp"), in2("to_cpp_decls.txt");
      std::string all((std::istreambuf_iterator<char>(in1)),std::istreambuf_iterator<char>());
      std::string d((std::istreambuf_iterator<char>(in2)),std::istreambuf_iterator<char>());
      std::ofstream o2("to_cpp.cpp");
      size_t p=all.find("int main(){\n");
      o2<<all.substr(0,p+12)<<d<<all.substr(p+12);
    }
    std::remove("to_cpp_decls.txt");
    log_fact("essay","日本語の翻訳",string(path)+" の文 "+std::to_string(made)+" 本を to_cpp.cpp に訳した (不通 "
        +std::to_string(miss)+")");
    std::fprintf(stderr,"[to-cpp] 文 %d 本 → to_cpp.cpp (不通 %d)\n",made,miss);
    return miss==0?0:2;
}

// ---- 別フロー: 日本語 → gate 段構造。前のブランチの circuit 骨格を借りる。 ----
// 分け方は jp2gate.tsv (gate名 \t 日本語の文)。訳し方は jp2cpp.tsv をそのまま使う。
// 1 文 1 gate の割り当てで、初めて出てきた順に段を作る。run は段を直列に回す。
struct GateRow { string gate, jp; };

static int circuit_flow(const char* path);

// ---- 別フロー: 要件 → コード → 自動判定。手書きの実装を挟まない。 ----
// 要件は kata.tsv (名 \t 初値 \t 掛け数 \t 足す数 \t 番目)。日本語の実装は
// kernel の文 (jp2cpp.tsv が受ける形) に要件の数値を入れて機械が書き、
// gate 段に組んで動かす。期待値は独立に計算し、出力と比べて判定する。
static int kata_flow(const char* path){
    FILE* f=fopen(path,"rb");
    if(!f){ std::fprintf(stderr,"kata: %s を開けない\n",path); return 1; }
    FILE* rf=fopen("kata_result.tsv","wb");
    int made=0, ok_all=0;
    char b[1<<12];
    while(std::fgets(b,sizeof(b),f)){
        string line=b; while(!line.empty()&&(line.back()=='\n'||line.back()=='\r')) line.pop_back();
        long long init=0,mul=0,add=0,n=0;
        char name[256];
        if(std::sscanf(b,"%255[^\t]\t%lld\t%lld\t%lld\t%lld",name,&init,&mul,&add,&n)!=5) continue;
        string nm(name);
        // 期待値を独立に計算 (生成したコードを使わない)
        std::vector<long long> u; u.push_back(init);
        while((long long)u.size()<n+1) u.push_back(u.back()*mul+add);
        long long expect=u[n];
        // 日本語の実装を機械が書く (kernel の文 + 要件の数値)
        string jp=nm+".jp";
        {   std::ofstream o(jp);
            o<<"列 u に "<<init<<" を入れる。\n";
            o<<"値 n を "<<n<<" とする。\n";
            o<<"値 c を 0 とする。\n";
            o<<"列 u の大きさが n に 1 を足したものに満たないあいだ繰り返す。\n";
            o<<"値 c を 列 u の終わりの値を "<<mul<<" 倍して "<<add<<" 足したものとする。\n";
            o<<"列 u に c を入れる。\n";
            o<<"繰り返しを閉じる。\n";
            o<<"列 u の n 番目が "<<expect<<" と違うなら 0 を返す。\n";
            o<<"列 u の n 番目を出す。\n";
            o<<"1 を返して良しとする。\n";
        }
        circuit_flow(jp.c_str());
        string cpp="/tmp/kata_"+nm+".cpp", bin="/tmp/kata_"+nm;
        {   std::ifstream in("to_cpp.cpp"); std::ofstream o(cpp);
            o<<in.rdbuf(); }
        int rc=std::system(("c++ -std=c++17 -O2 -Wall "+cpp+" -o "+bin+" 2>/dev/null").c_str());
        string out, verdict;
        if(rc!=0) verdict="cpp が組めない";
        else{
            std::string cmd=bin+" 2>/dev/null";
            FILE* p=popen(cmd.c_str(),"r");
            if(p){ char rb[256];
                while(std::fgets(rb,sizeof(rb),p)){
                    std::string row=rb;
                    while(!row.empty()&&(row.back()=='\n'||row.back()==' ')) row.pop_back();
                    if(!row.empty()&&row.find_first_not_of("-0123456789")==string::npos){ out=row; break; }
                }
                pclose(p); }
            verdict=(out==std::to_string(expect))?"不通 0 で値が合う":"値が例示と合わない";
        }
        if(verdict=="不通 0 で値が合う") ok_all++;
        made++;
        if(rf) std::fprintf(rf,"%s\tout=%s\twant=%lld\t%s\n",nm.c_str(),out.c_str(),expect,verdict.c_str());
        log_fact("essay","要件からのコード",nm+" は要件 (初値 "+std::to_string(init)
            +"、"+std::to_string(mul)+" 倍して "+std::to_string(add)+") から機械が書き、"
            +verdict+" (出力 "+out+"、期待 "+std::to_string(expect)+")");
        std::fprintf(stderr,"[kata] %s: %s (出力 %s、期待 %lld)\n",
            nm.c_str(),verdict.c_str(),out.c_str(),expect);
    }
    fclose(f); if(rf) fclose(rf);
    std::fprintf(stderr,"[kata] %d 件のうち %d 件が通った\n",made,ok_all);
    return made>0&&ok_all==made?0:2;
}

static int circuit_flow(const char* path){
    jp2cpp_load();
    if(jp2cpp_rows.empty()){ std::fprintf(stderr,"circuit: jp2cpp.tsv がない\n"); return 1; }
    std::vector<GateRow> gates;
    { FILE* f=fopen("jp2gate.tsv","rb"); if(!f){ std::fprintf(stderr,"circuit: jp2gate.tsv がない\n"); return 1; }
      char b[1<<12];
      while(std::fgets(b,sizeof(b),f)){
          string line=b; while(!line.empty()&&(line.back()=='\n'||line.back()=='\r')) line.pop_back();
          if(line.empty()||line[0]=='#') continue;
          size_t t=line.find('\t'); if(t==string::npos) continue;
          gates.push_back({line.substr(0,t),line.substr(t+1)});
      } fclose(f); }
    FILE* f=fopen(path,"rb");
    if(!f){ std::fprintf(stderr,"circuit: %s を開けない\n",path); return 1; }
    // 文ごとに gate を割り当て、gate の列 (出た順) に文を集める
    std::vector<std::pair<string,std::vector<string>>> seg;   // (gate名, 文の列)
    char b[1<<12]; int made=0, miss=0;
    while(std::fgets(b,sizeof(b),f)){
        string line=b; while(!line.empty()&&(line.back()=='\n'||line.back()=='\r')) line.pop_back();
        // コメント (# と //) と空行は読み飛ばす
        if(line.empty()||line[0]=='#') continue;
        if(line.size()>1&&line[0]=='/'&&line[1]=='/') continue;
        string g, prev=(seg.empty()?string():seg.back().first);
        // 同じ文を複数の gate が引き受ける場合は前の gate を優先 (閉じなど共通の文のため)
        for(auto&r:gates){
            if(r.jp.find('@')!=string::npos){   // 型の行: 穴で当てる (値が違うだけの文を 1 行で受ける)
                std::vector<string> sl;
                if(jp_match(jp_tokens(r.jp),line,sl)){ g=r.gate; if(g==prev) break; }
                continue;
            }
            if(r.jp==jp_nospace(line)||jp_nospace(r.jp)==jp_nospace(line)){ g=r.gate; if(g==prev) break; }
        }
        if(g.empty()){ miss++; jp_ask_lookup(line,path);
            log_fact("essay","gate の割り当て","不通 "+line);
            std::fprintf(stderr,"[circuit] 不通: %s\n",line.c_str()); continue; }
        if(seg.empty()||seg.back().first!=g) seg.push_back({g,{}});
        seg.back().second.push_back(line); made++;
    }
    fclose(f);
    // 骨格を組む (twice-final.cpp の形: gate 関数 + run が直列に回す)
    std::ofstream out("to_cpp.cpp");
    out<<"// generated by essay --to-cpp --circuit (表: jp2cpp.tsv + jp2gate.tsv)\n";
    out<<"#include <iostream>\n#include <cstddef>\n#include <vector>\n\n";
    // 使った名前の宣言 (gate の外, 骨格の先頭に置く)
    {
        std::set<string> names;
        for(auto&s:seg) for(auto&l:s.second)
            for(auto&n:jp2cpp_rows) if(n.kind=="名"&&l.find(n.jp)!=string::npos) names.insert(n.jp);
        for(auto&r:jp2cpp_rows) if(r.kind=="decl"&&names.count(r.jp)) out<<r.cpp<<"\n";
        out<<"\n";
    }
    // 文脈の文 (jp2prose.tsv)。gate の注釈にそのまま出し、explain が借りる
    std::map<string,string> prose;
    { FILE* pf=fopen("jp2prose.tsv","rb"); if(pf){ char p[1<<12];
      while(std::fgets(p,sizeof(p),pf)){
          string line=p; while(!line.empty()&&(line.back()=='\n'||line.back()=='\r')) line.pop_back();
          if(line.empty()||line[0]=='#') continue;
          size_t t=line.find('\t'); if(t==string::npos) continue;
          prose[line.substr(0,t)]=line.substr(t+1);
      } fclose(pf); } }
    for(size_t s=0;s<seg.size();s++){
        out<<"/* gate "<<seg[s].first<<" (段 "<<s<<")\n";
        if(prose.count(seg[s].first)) out<<"   "<<prose[seg[s].first]<<"\n";
        out<<" */\n";
        out<<"static bool gate_"<<seg[s].first<<"() {\n";
        int depth=0; string last;
        for(auto&line:seg[s].second){
            bool hit=false; int delta=0;
            for(auto&r:jp2cpp_rows){
                if(r.kind!="文") continue;
                auto toks=jp_tokens(r.jp);
                std::vector<string> sl;
                if(!jp_match(toks,line,sl)) continue;
                string cpp=r.cpp;
                size_t tab=r.cpp.rfind('\t');
                if(tab!=string::npos){
                    string hint=r.cpp.substr(tab+1);
                    if(hint=="+1"){ cpp=r.cpp.substr(0,tab); delta=+1; }
                    else if(hint=="-1"){ cpp=r.cpp.substr(0,tab); delta=-1; }
                }
                for(size_t k=0;k<sl.size();k++){
                    string from="$"+std::to_string(k+1), to=jp_expr(sl[k],0);
                    size_t p;
                    while((p=cpp.find(from))!=string::npos) cpp.replace(p,from.size(),to);
                }
                if(delta<0) depth+=delta;
                out<<"    ";
                for(int d=0;d<depth*2;d++) out<<' ';
                out<<cpp<<"\n";
                if(delta>0) depth+=delta;
                last=cpp; hit=true; break;
            }
            if(!hit){ miss++; out<<"    // ? "<<line<<"\n"; }
        }
        if(last.compare(0,6,"return")!=0) out<<"    return true;\n";
        out<<"}\n\n";
    }
    out<<"int run() {\n    bool ok = true;\n";
    for(size_t s=0;s<seg.size();s++)
        out<<"    ok = gate_"<<seg[s].first<<"() && ok; // 段 "<<s<<"\n";
    out<<"    std::printf(\"circuit: %s\\n\", ok ? \"ok\" : \"ng\");\n    return ok ? 0 : 1;\n}\n\n";
    out<<"int main() { return run(); }\n";
    out.close();
    log_fact("essay","gate 段の翻訳",string(path)+" の文 "+std::to_string(made)+" 本を "
        +std::to_string(seg.size())+" 段の circuit に訳した (不通 "+std::to_string(miss)+")");
    std::fprintf(stderr,"[circuit] 文 %d 本 → %d 段 → to_cpp.cpp (不通 %d)\n",made,(int)seg.size(),miss);
    return miss==0?0:2;
}

// webfetch が失敗語の断片を failed.tsv に残したときの入口。
// Web を再取得せず、terms.tsv とローカルコーパスだけで essay.txt に書く。
struct FailedEssayRow { string term, context, source, reason; };

static string failed_clip(string s,size_t max){
    size_t nl=s.find('\n');
    if(nl!=string::npos) s=s.substr(0,nl);
    if(s.size()>max){
        size_t n=max;
        while(n>0&&((unsigned char)s[n]&0xC0)==0x80) n--;
        s=s.substr(0,n);
    }
    return s;
}

static string failed_local_excerpt(const string& corpus,const string& term){
    size_t p=corpus.find(term);
    if(p==string::npos) return "";
    size_t b=corpus.rfind('\n',p);
    size_t e=corpus.find('\n',p);
    if(e==string::npos) e=corpus.size();
    return failed_clip(corpus.substr(b==string::npos?0:b+1,e-(b==string::npos?0:b+1)),1200);
}

static vector<string> failed_split(const string& line){
    vector<string> c;
    size_t p=0;
    while(true){
        size_t t=line.find('\t',p);
        if(t==string::npos){ c.push_back(line.substr(p)); break; }
        c.push_back(line.substr(p,t-p)); p=t+1;
    }
    return c;
}

struct FailedDnsRow { string term, name, ip, seed, reason; };

static bool failed_dns_ipv4(const string& ip){
    if(ip.empty()||ip=="(Aなし)") return false;
    unsigned char buf[4];
    return inet_pton(AF_INET,ip.c_str(),buf)==1;
}

static vector<FailedDnsRow> failed_dns_rows(){
    vector<FailedDnsRow> out;
    std::ifstream in("dns_names.tsv");
    string line;
    while(std::getline(in,line)){
        if(!line.empty()&&line.back()=='\r') line.pop_back();
        if(line.empty()||line[0]=='#') continue;
        vector<string> c=failed_split(line);
        // 旧形式の3列は失敗語との対応が取れないので対象外。
        if(c.size()<5) continue;
        FailedDnsRow r;
        r.name=c[0]; r.ip=c[1]; r.reason=c[2];
        r.term=hex_maybe(c[3]); r.seed=hex_maybe(c[4]);
        if(r.term.empty()||!failed_dns_ipv4(r.ip)) continue;
        out.push_back(r);
    }
    return out;
}

static int failed_essay_flow(){
    std::ifstream in("failed.tsv");
    if(!in) return -1;   // failed.tsv が無ければ通常の essay を続ける
    vector<FailedEssayRow> rows;
    string line;
    while(std::getline(in,line)){
        if(!line.empty()&&line.back()=='\r') line.pop_back();
        if(line.empty()||line[0]=='#') continue;
        vector<string> c=failed_split(line);
        FailedEssayRow r;
        if(c.size()>=4){
            r.term=hex_maybe(c[0]); r.context=hex_maybe(c[1]);
            r.source=hex_maybe(c[2]); r.reason=hex_maybe(c[3]);
        }else if(c.size()==3){
            r.term=hex_maybe(c[0]); r.context=hex_maybe(c[1]); r.source=hex_maybe(c[2]);
        }else if(c.size()==2){
            r.term=hex_maybe(c[0]); r.context=hex_maybe(c[1]);
        }else if(c.size()==1) r.term=hex_maybe(c[0]);
        if(!r.term.empty()) rows.push_back(r);
    }
    in.close();
    if(rows.empty()){ std::remove("failed.tsv"); return 0; }

    std::map<string,string> explanations;
    { std::ifstream tf("terms.tsv"); string l;
      while(std::getline(tf,l)){
        if(!l.empty()&&l.back()=='\r') l.pop_back();
        if(l.empty()||l[0]=='#') continue;
        size_t t1=l.find('\t'); if(t1==string::npos) continue;
        if(essay_categories::trigger(l.substr(0,t1))!=essay_categories::Signal::term) continue;
        size_t t2=l.find('\t',t1+1); if(t2==string::npos) continue;
        explanations[l.substr(t1+1,t2-t1-1)]=l.substr(t2+1);
      } }
    string corpus;
    auto read_corpus=[&](const char* path){
        FILE* f=fopen(path,"rb"); if(!f) return;
        char b[65536]; size_t n;
        while((n=fread(b,1,sizeof b,f))>0) corpus.append(b,n);
        fclose(f);
    };
    read_corpus("corpus_chat.txt");
    read_corpus("corpus_cpp.txt");

    vector<FailedDnsRow> dns_rows=failed_dns_rows();
    struct Group { string term; vector<FailedEssayRow> rows; };
    vector<Group> groups;
    for(const auto& r:rows){
        bool found=false;
        for(auto& g:groups) if(g.term==r.term){
            g.rows.push_back(r); found=true; break;
        }
        if(!found){ Group g; g.term=r.term; g.rows.push_back(r); groups.push_back(g); }
    }

    std::ofstream out("essay.txt",std::ios::app);
    if(!out){ log_fact("essay","失敗語のessay","essay.txt を開けない"); return 1; }
    for(const auto& g:groups){
        string section=g.term+"について、取得できた情報から書く。\n";
        bool has_info=false;
        auto ex=explanations.find(g.term);
        if(ex!=explanations.end()){
            section+="　"+ex->second+"\n"; has_info=true;
        }
        std::set<string> seen_fragment;
        for(const auto& r:g.rows){
            string fragment=r.context;
            bool local=fragment.empty();
            if(local) fragment=failed_local_excerpt(corpus,g.term);
            if(fragment.empty()) continue;
            string key=(local?"local:":"source:")+r.source+"\n"+fragment;
            if(!seen_fragment.insert(key).second) continue;
            section+="　取得済みの情報";
            if(!r.source.empty()) section+=" ("+r.source+")";
            section+=": "+failed_clip(fragment,1600)+"\n";
            has_info=true;
        }
        string dns_section;
        int dns_count=0;
        std::set<string> seen_dns;
        for(const auto& d:dns_rows){
            if(d.term!=g.term) continue;
            if(!seen_dns.insert(d.name+"\n"+d.ip).second) continue;
            if(dns_count>=8) break;
            dns_section+="　DNSで有効な名前: "+d.name+" ("+d.ip+")";
            if(!d.seed.empty()) dns_section+=" ["+d.seed+"]";
            dns_section+="\n";
            dns_count++;
        }
        if(!has_info&&dns_section.empty())
            section+="　既存データに説明がなかった。失敗語として残す。\n";
        section+=dns_section;
        out<<section;
        std::printf("%s",section.c_str());
        log_fact("essay","失敗語のessay",g.term+" の essay を essay.txt に書いた");
    }
    out.close();
    if(!out){ log_fact("essay","失敗語のessay","essay.txt の書き込みに失敗した"); return 1; }
    if(std::remove("failed.tsv")!=0){
        log_fact("essay","失敗語のessay","failed.tsv を消せない (次回も再試行する)");
        return 1;
    }
    return 0;
}

int main(int argc,char**argv){
    // 通常の () ネストを、意味解釈せずインデントで整形する。
    if(argc>2&&std::strcmp(argv[1],"--nest")==0) return nest_flow(argv[2]);
    // webfetch の失敗語をローカルの材料だけで essay にする。
    if(argc>1&&std::strcmp(argv[1],"--failed")==0){
        int rc=failed_essay_flow();
        return rc<0?0:rc;
    }
    // 別フロー: 日本語 → cpp。jp2cpp.tsv の表を読んで訳す。
    if(argc>2&&std::strcmp(argv[1],"--to-cpp")==0){
        if(argc>3&&std::strcmp(argv[3],"--circuit")==0) return circuit_flow(argv[2]);
        return to_cpp_flow(argv[2]);
    }
    // 括の記法の試し開き: --braces "(}x)"
    if(argc>2&&std::strcmp(argv[1],"--braces")==0){
        std::printf("%s\n",jp_braces(argv[2]).c_str());
        return 0;
    }
    // 別フロー: 要件 → コード → 自動判定。手書きを挟まない。
    if(argc>2&&std::strcmp(argv[1],"--kata")==0){
        return kata_flow(argv[2]);
    }
    // 別フロー: コードの日本語翻訳。essay 生成とは出力も経路も分ける
    if(argc>2&&std::strcmp(argv[1],"--explain")==0){
        int rc=explain_code(argc,argv);
        int maxlines=1000000;
        for(int i=3;i<argc;i++)
            if(argv[i][0]>='0'&&argv[i][0]<='9') maxlines=std::atoi(argv[i]);
        translate_flow(argv[2],maxlines);   // 2 つめ: 制御文の翻訳と解説
        return rc;
    }
    // 読みを分ける:
    //   --skim : 飛ばし読み。つながり (回路で結ばれた語) だけを拾って文を組む。取得しない。
    //   --read : 普通読み。文脈を全部読む。飛ばし読みを通さない。
    //   無指定 : 従来どおり (つながりがあれば飛ばし読み、無ければ普通読み)。
    const bool want_skim = argc>1 && std::strcmp(argv[1],"--skim")==0;
    const bool want_read = argc>1 && std::strcmp(argv[1],"--read")==0;
    if(want_skim) return quick_essay()?0:1;
    // --mixed : 切れ目で区切り、言語ごとに普通読み (日本語) / 飛ばし読み (それ以外) に分ける
    if(argc>1 && std::strcmp(argv[1],"--mixed")==0){
        std::ifstream bf("corpus_cpp.txt",std::ios::binary);
        if(!bf){ std::fprintf(stderr,"corpus_cpp.txt がない\n"); return 1; }
        const string body((std::istreambuf_iterator<char>(bf)),std::istreambuf_iterator<char>());
        const mixed_reading::Result r=mixed_reading::read_mixed(body);
        auto dump=[](const char* path,const std::vector<string>& lines){
            FILE* f=fopen(path,"wb"); if(!f) return;
            for(string l:lines){                       /* 区間末尾の改行は 1 つにまとめる */
                while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
                std::fprintf(f,"%s\n",l.c_str());
            }
            fclose(f);
        };
        dump("mixed_read.txt",r.read_lines);
        dump("mixed_skim.txt",r.skim_lines);
        std::fprintf(stderr,"[切れ目] 普通読み %zu 区間 / 飛ばし読み %zu 区間 / 言語の切り替え %d 回\n",
            r.read_lines.size(),r.skim_lines.size(),r.switches);
        return 0;
    }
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
    if(!want_read && quick_essay()) return 0;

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
                ctx=chain_layers::filter_by_layers(term,ctx);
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
                    // 「こと」の「と」は助詞ではない (形式名詞。こ だけで切ると文末に こ が残る)
                    else if(j=="と" && i>=3 && text.compare(i-3,3,"こ")==0){ }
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
                if(essay_categories::trigger(line.substr(0,t))!=essay_categories::Signal::term) continue;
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
                    const auto role_signal=essay_categories::trigger(role);
                    size_t t2=line.find('\t',t1+1);
                    string txt = t2==string::npos?line.substr(t1+1):line.substr(t2+1);
                    if(role_signal==essay_categories::Signal::explore){
                        jp_ask_lookup(txt,"探究");
                        continue;
                    }
                    if(role_signal==essay_categories::Signal::fact) rows.push_back({role,txt});
                    else if(role_signal!=essay_categories::Signal::count&&!rows.empty()) rows.push_back({role,txt});
                } } }
        // ---- 読み手ごとの判定 → 論のつながりで全文/圧縮を決めてから本文を組む ----
        // 群に分ける (1 群 = 事実 1 つ + それに続く役割の文)
        std::vector<std::vector<std::pair<string,string>>> grp;
        for(const auto& r:rows){
            if(essay_categories::trigger(r.first)==essay_categories::Signal::fact||grp.empty()) grp.push_back({r});
            else grp.back().push_back(r);
        }
        // verdicts.tsv を 1 回読む (条件 TAB 結論)
        std::vector<std::pair<string,string>> verdicts;
        {   FILE* vf=fopen("verdicts.tsv","rb");
            if(vf){ string b; char buf[1<<16]; size_t n;
                while((n=fread(buf,1,sizeof(buf),vf))>0) b.append(buf,n);
                fclose(vf);
                size_t p=0;
                while(p<b.size()){
                    size_t e=b.find('\n',p); if(e==string::npos) e=b.size();
                    string line=b.substr(p,e-p); p=e+1;
                    size_t t=line.find('\t'); if(t==string::npos) continue;
                    verdicts.push_back({line.substr(0,t),line.substr(t+1)});
                } } }
        string essay2;
        int kept=0, folded=0;
        bool any_verdict=false;
        for(const auto& g:grp){
            // 群の本文 (条件照合と構造検査の相手)
            string gt;
            bool has_use=false, has_crit=false, has_envy=false;
            string own_method, new_method;
            for(const auto& r:g){
                gt+=r.second;
                const auto role=essay_categories::trigger(r.first);
                if(role==essay_categories::Signal::useful) has_use=true;
                if(role==essay_categories::Signal::critique) has_crit=true;
                if(role==essay_categories::Signal::here) own_method=r.second;
                if(role==essay_categories::Signal::jealousy){ has_envy=true; new_method=r.second; }
            }
            if(own_method.empty()&&!g.empty()) own_method=g.front().second;
            // 判定を当てる (かっこ内の語が群の本文に載る条件だけ)
            string block;
            for(const auto& v:verdicts){
                string cond=v.first;
                size_t b1=cond.find('('),b2=cond.rfind(')');
                string key=(b1!=string::npos&&b2!=string::npos&&b2>b1)?cond.substr(b1+1,b2-b1-1):cond;
                if(key.size()<2||gt.find(key)==string::npos) continue;
                block+="　この読み手("+cond+")には、"+v.second+"\n";
                any_verdict=true;
            }
            // 構造と判定の欠けは log に残す (見なかったことにしない)
            if(has_envy)
                log_fact("essay","嫉妬の比較",
                    "既存の個性・手順「"+own_method+"」を基準に新しい方法「"+new_method+
                    "」を比較し、有効な部分を既存手順に従う形で組み込む");
            if(!has_use){
                log_fact("essay","構造の欠落",
                    g.front().second+" の群には有用を言う文が無く、読み手の得る利益が書かれていない");
            } else if(block.empty()&&!has_crit){
                log_fact("essay","判定の欠落",
                    g.front().second+" の群は verdicts.tsv のどの読み手の条件にも載らず、有利不利の判断が出ていない");
            }
            // 論のつながり: 判断か批判を持つ群だけ全文で流す。持たない群は
            // 事実の 1 行に畳む (判断の付かない説明を羅列すると論が濁るため)。
            if(!essay2.empty()) essay2+="\n";
            if(block.empty()&&!has_crit&&!has_envy){
                essay2+=g.front().second+"\n";
                folded++;
            } else {
                for(const auto& r:g)
                    essay2+=(essay_categories::trigger(r.first)==essay_categories::Signal::fact?r.second:"　"+r.second)+"\n";
                if(has_envy)
                    essay2+="　既存の個性・手順「"+own_method+"」を基準に新しい方法「"+new_method+
                        "」を比べ、有効な部分を既存手順に従う補助手段として組み込む。\n";
                if(!block.empty()) essay2+="\n　この群を読む人ごとの判断:\n"+block;
                kept++;
            }
        }
        if(grp.empty()||!any_verdict)
            log_fact("essay","判定の空白","chain.tsv のどの群も verdicts.tsv の条件に載らなかった。読み手ごとの判断は 1 つも出なかった");
        if(folded>0)
            log_fact("essay","論の圧縮","群 "+jp_ken((long)grp.size())+" のうち判断や批判の付いた "+jp_ken(kept)+" 群は全文で残し、付かない "+jp_ken(folded)+" 群は事実の 1 行に畳んだ (論のつながりを保つ)");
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

    // ---- 次に調べる語を**自分で**指定する (既存の探究語を残して追加) ----
    // interest 上位の種のうち、まだ説明 (terms.tsv) も文脈 (精査通過) も
    // 持たない語を 3 つ選んで書く。webfetch がこのファイルを読み、
    // 既に context.tsv にある語は webfetch 側で飛ばされる。
    // 検索語は人ではなく essay の interest が決める (自律の 1 歩)。
    {
        std::set<string> known=ctx_terms;
        for(const auto& kv:term_expl) known.insert(kv.first);
        std::set<string> queued;
        { std::ifstream qin("queries.tsv"); string q;
          while(std::getline(qin,q)) if(!q.empty()) queued.insert(q); }
        int nq=0;
        FILE* qf=fopen("queries.tsv","ab");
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
                const string encoded=hex_encode(t);
                if(!queued.insert(encoded).second) continue;
                std::fprintf(qf,"%s\n",encoded.c_str());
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
