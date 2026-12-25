// think.cpp — 思考パターン。分岐は 1 本: 走査 1 回で score を出し、
// score が分岐を決め、必要な情報は store.tsv に書く。
//   score = 弱点率 = (根拠のない比較 + 曖昧語) / 文数
//   score > 0.5 → 絶望 (手で書く、効率化は後回し)
//   それ以外   → 進む (最小の一歩 1 つ)
// 失敗した文の構造は patterns.tsv へ (次に同じ構造で書けるように)。
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>
#include "chain_layers.hpp"
#include "essay_categories.hpp"

using std::string;
static int u8len(unsigned char c){ return c<0x80?1:(c<0xE0?2:(c<0xF0?3:4)); }

int main(){
    string essay;
    if(FILE* f=fopen("essay.txt","rb")){ char b[1<<16]; size_t n; while((n=fread(b,1,sizeof(b),f))>0) essay.append(b,n); fclose(f); }
    if(essay.empty()){ puts("essay.txt がない"); return 1; }

    // --- 走査 1 回: 文数 / 弱点数 / 失敗文だけを集める ---
    int sentences=0, weak=0;
    std::vector<string> fails;
    size_t pos=0;
    while(pos<essay.size()){
        size_t e=essay.find("\xE3\x80\x82",pos);           // 。
        string sent=essay.substr(pos,(e==string::npos?essay.size():e+3)-pos);
        pos = (e==string::npos)?essay.size():e+3;
        if(sent.size()<4) continue;
        sentences++;
        bool ev = sent.find_first_of("0123456789")!=string::npos;
        bool cmp = sent.find("勝つ")!=string::npos||sent.find("遅い")!=string::npos;
        bool amb = sent.find("ことがある")!=string::npos||sent.find("かもしれない")!=string::npos;
        if((cmp&&!ev)||amb){ weak++; fails.push_back(sent); }
        if(sent.size()<8) fails.push_back(sent);
    }

    // --- 両論が出ていないかの走査 (同じ 1 回に含める) ---
    bool con = essay.find("より不利")!=string::npos;   // トリガは「より不利」のみ
    string verdict;
    if(con){
        // 場合ごとに明示する (verdicts.tsv)
        verdict=string(essay_categories::case_split)+": ";
        FILE* vf=fopen("verdicts.tsv","rb");
        if(vf){ string b; char buf[1<<16]; size_t n;
            while((n=fread(buf,1,sizeof(buf),vf))>0) b.append(buf,n);
            fclose(vf);
            size_t p=0;
            while(p<b.size()){
                size_t e=b.find('\n',p); if(e==string::npos) e=b.size();
                string line=b.substr(p,e-p); p=e+1;
                size_t tb=line.find('\t'); if(tb==string::npos) continue;
                verdict+="[この場合("+line.substr(0,tb)+")では、"+line.substr(tb+1)+"] ";
            } }
    }

    // --- store に必要情報を書く (then/now: 1 行 = 1 回の走査) ---
    {
        std::ofstream s("store.tsv",std::ios::app);
        s<<essay_categories::scan<<"\t文数="<<sentences<<"\t弱点="<<weak<<"\t弱点率="
         <<(sentences?(double)weak/sentences:0);
        if(!verdict.empty()) s<<"\t判定=場合分けあり(verdicts.tsv参照)";
        s<<"\n";
    }

    // --- 分岐は 1 本 ---
    bool despair = sentences==0 || weak*2>sentences;
    std::ofstream log("think_log.txt",std::ios::app);
    if(despair){
        string msg="アルゴリズムが良いと思えない。手で書くしかない。効率いい実装は後回し。";
        log<<essay_categories::despair<<"\t"<<msg<<"\n"; printf("[%.*s] %s\n",(int)essay_categories::despair.size(),essay_categories::despair.data(),msg.c_str());
        std::ofstream t("todo.tsv",std::ios::app);
        string step="手で最小実装を 1 つ動かす (essay の文末規則を 1 つだけ検証)";
        t<<essay_categories::progress<<"\t"<<step<<"\n";
        printf("[%.*s] %s\n",(int)essay_categories::progress.size(),essay_categories::progress.data(),step.c_str());
        if(!verdict.empty()){ log<<essay_categories::thought<<"\t"<<verdict<<"\n"; printf("[%.*s] %s\n",(int)essay_categories::thought.size(),essay_categories::thought.data(),verdict.c_str()); }
    } else {
        string msg="弱点 "+std::to_string(weak)+"/"+std::to_string(sentences)+"。次の一歩: 根拠の数字を 1 つ足す";
                log<<essay_categories::progress<<"\t"<<msg<<"\n"; printf("[%.*s] %s\n",(int)essay_categories::progress.size(),essay_categories::progress.data(),msg.c_str());
    }

    // --- 失敗を認める: 構造を保存 (次に同じ構造で書けるように) ---
    if(!fails.empty()){
        std::ofstream p("patterns.tsv",std::ios::app);
        for(const auto& f:fails) p<<essay_categories::failure<<"_"<<u8len((unsigned char)f[0])<<"文字頭\t"<<f<<"\n";
        printf("[%.*s] %zu 件の文構造を patterns.tsv に保存\n",(int)essay_categories::failure.size(),essay_categories::failure.data(),fails.size());
    }

    // --- 読み替え手順: (1) ひらがなを漢字にして意味が通るか試す (2) 通らなければひらがなで読む ---
    //  「意味が通る」の判定: 読み替えた文節がコーパスに存在する (一度は人間の書いた日本語だった)
    {
        // コーパスに存在する文節の集合
        string corpus;
        if(FILE* f=fopen("corpus_cpp.txt","rb")){ char b[1<<16]; size_t n; while((n=fread(b,1,sizeof(b),f))>0) corpus.append(b,n); fclose(f); }
        // 文脈 (context.tsv: 語 \t 出典URL \t 文脈) があれば判定材料に足す
        // 文脈 (context.tsv) は全文でなく、タグ→鎖の 2 段で絞った行だけ足す (essay と同じ表)
        std::ifstream cx("context.tsv");
        if(cx){
            std::string l;
            while(std::getline(cx,l)){
                size_t t1=l.find('\t'); if(t1==std::string::npos) continue;
                size_t t2=l.find('\t',t1+1); if(t2==std::string::npos) continue;
                size_t t3=l.find('\t',t2+1);
                std::string ctx=(t3==std::string::npos)?l.substr(t2+1):l.substr(t2+1,t3-t2-1);
                for(size_t p=0;(p=ctx.find("\\n",p))!=std::string::npos;) ctx.replace(p,2,"\n");
                corpus+=chain_layers::filter_by_layers(l.substr(0,t1),ctx);
                corpus+='\n';
            }
        }
        std::ofstream log2("think_log.txt",std::ios::app);
        // 対応表 (kanji_map.tsv: かな TAB 漢字)
        std::map<string,string> k2k;
        { FILE* f=fopen("kanji_map.tsv","rb"); if(f){
            char line[512];
            while(fgets(line,sizeof(line),f)){
                char* tab=strchr(line,'\t'); if(!tab) continue;
                *tab=0; char* end=strchr(tab+1,'\n'); if(end)*end=0;
                k2k[line]=tab+1;
            } fclose(f);} }
        // 失敗文 (断片) に対して読み替えを試す
        for(const auto& f0:fails){
            string try_kanji=f0;
            for(const auto& kv:k2k){
                size_t p;
                while((p=try_kanji.find(kv.first))!=string::npos)
                    try_kanji.replace(p,kv.first.size(),kv.second);
            }
            bool in_corpus = !corpus.empty() && corpus.find(try_kanji)!=string::npos;
            if(in_corpus){
                log2<<essay_categories::rewrite<<"\t漢字で通った: "<<f0<<" → "<<try_kanji<<"\n";
                printf("[%.*s] 漢字で通った: %s → %s\n",(int)essay_categories::rewrite.size(),essay_categories::rewrite.data(),f0.c_str(),try_kanji.c_str());
            } else {
                log2<<essay_categories::rewrite<<"\t漢字でも通らない、ひらがなのまま読む: "<<f0<<"\n";
                printf("[%.*s] 漢字でも通らない、ひらがなのまま: %s\n",(int)essay_categories::rewrite.size(),essay_categories::rewrite.data(),f0.c_str());
            }
        }
    }
    return 0;
}
