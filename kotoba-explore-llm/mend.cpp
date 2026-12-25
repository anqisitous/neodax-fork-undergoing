// mend.cpp — 修繕。think が見つけた弱点を、書いた側から直す。
//   ループ: essay → think (弱点を数える) → mend (言い直す) → think ...
//   弱い文の行き先は 3 つ:
//     1) 場合に当てはまる → verdicts.tsv の人間の文で言い直す (根拠の数字も付いてくる)
//     2) もう同じ結論が書いてある → 重複なので言わない
//     3) どちらでもない → 根拠がないので言わない (未解決.tsv に退避)
//   切れ端 (文頭がひらがな 1 文字だけ、8 バイト未満) も同じ道を通す。
//   essay.txt は初回だけ essay.txt.bak に写してから書き換える。
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

using std::string;
static const char* MARU = "\xE3\x80\x82";          // 。
static const char* ZENKU = "\xE3\x80\x80";         // 　 (注釈行の段下げ)

static string read_file(const char* path){
    string out; FILE* f=fopen(path,"rb");
    if(f){ char b[1<<16]; size_t n; while((n=fread(b,1,sizeof(b),f))>0) out.append(b,n); fclose(f); }
    return out;
}
static void write_file(const char* path,const string& s){
    FILE* f=fopen(path,"wb"); if(f){ fwrite(s.data(),1,s.size(),f); fclose(f); }
}
static void append_file(const char* path,const string& s){
    FILE* f=fopen(path,"ab"); if(f){ fwrite(s.data(),1,s.size(),f); fclose(f); }
}

struct Verdict { string key; string text; };

static void load_verdicts(std::vector<Verdict>& out){
    string b=read_file("verdicts.tsv"); size_t p=0;
    while(p<b.size()){
        size_t e=b.find('\n',p); if(e==string::npos) e=b.size();
        string line=b.substr(p,e-p); p=e+1;
        size_t tb=line.find('\t'); if(tb==string::npos) continue;
        string label=line.substr(0,tb), text=line.substr(tb+1);
        if(!text.empty()&&text.back()=='\r') text.pop_back();
        // 結末は連結時に付けるので外しておく
        if(text.size()>=3 && text.compare(text.size()-3,3,MARU)==0) text.resize(text.size()-3);
        // 場合の名前は括弧の中身、なければラベル全体
        string key=label;
        size_t o=label.find('('), c=label.rfind(')');
        if(o!=string::npos&&c!=string::npos&&c>o) key=label.substr(o+1,c-o-1);
        out.push_back({key,text});
    }
}

// think.cpp と同じ弱点の定義: 根拠のない比較、曖昧語
static bool is_weak(const string& sent){
    bool ev  = sent.find_first_of("0123456789")!=string::npos;
    bool cmp = sent.find("勝つ")!=string::npos||sent.find("遅い")!=string::npos;
    bool amb = sent.find("ことがある")!=string::npos||sent.find("かもしれない")!=string::npos;
    return (cmp&&!ev)||amb;
}

// ひらがな 1 文字 (E3 81 xx / E3 82 xx で 9F まで)
static bool is_hiragana(const string& ch){
    if(ch.size()<3) return false;
    unsigned char b0=ch[0], b1=ch[1], b2=ch[2];
    return b0==0xE3 && (b1==0x81 || (b1==0x82&&b2<=0x9F));
}

// 切れ端: 文頭のひらがなが 1 文字だけで、次が漢字・カタカナ・英数字
// (「うなL2…」「ら見て…」)。「ここでは」「ただし」は 2 文字続くので残る
static bool fragment_head(const string& sent){
    if(!is_hiragana(sent)) return false;
    return sent.size()>=6 && !is_hiragana(sent.substr(3,3));
}

struct Scan { int sentences=0, weak=0; };
static Scan scan(const string& essay){
    Scan s; size_t pos=0;
    while(pos<essay.size()){
        size_t e=essay.find(MARU,pos);
        string sent=essay.substr(pos,(e==string::npos?essay.size():e+3)-pos);
        pos=(e==string::npos)?essay.size():e+3;
        if(sent.size()<4) continue;
        s.sentences++;
        if(is_weak(sent)||sent.size()<8) s.weak++;
    }
    return s;
}

int main(){
    string essay=read_file("essay.txt");
    if(essay.empty()){ puts("essay.txt がない"); return 1; }
    std::vector<Verdict> vs; load_verdicts(vs);
    Scan before=scan(essay);

    string out, unresolved;
    int fixed=0, dup=0, dropped=0;
    size_t lp=0;
    while(lp<essay.size()){
        size_t le=essay.find('\n',lp); if(le==string::npos) le=essay.size();
        string line=essay.substr(lp,le-lp);
        lp=(le==essay.size())?le:le+1;

        // 行頭の全角空白は注釈の段下げ。保存してから削る
        string indent; size_t b=0;
        while(b+3<=line.size()&&line.compare(b,3,ZENKU)==0){ indent+=ZENKU; b+=3; }
        string body=line.substr(b), newline;

        size_t pos=0;
        while(pos<body.size()){
            size_t e=body.find(MARU,pos);
            string sent=body.substr(pos,(e==string::npos?body.size():e+3)-pos);
            pos=(e==string::npos)?body.size():e+3;
            if(e==string::npos){ newline+=sent; break; }      // 句点の無い残りはそのまま
            if(sent.size()<4){ newline+=sent; continue; }

            bool bad = is_weak(sent)||sent.size()<8||fragment_head(sent);
            if(!bad){ newline+=sent; continue; }

            // 1) 場合に当てはまるか
            const Verdict* hit=nullptr;
            for(const auto& v:vs) if(!v.key.empty()&&sent.find(v.key)!=string::npos){ hit=&v; break; }
            if(hit){
                // 2) もう書いてあるなら重複を言わない
                if(essay.find(hit->text)!=string::npos){ dup++; continue; }
                // essay の場合分けと同じ形で言い直す
                string said="この読み手("+hit->key+")には、"+hit->text+MARU;
                if(is_weak(said)){ unresolved+=sent+"\n"; dropped++; continue; }
                newline+=said; fixed++;
                printf("言い直し: %s\n    → %s\n", sent.c_str(), said.c_str());
                continue;
            }
            // 3) 根拠がないので言わない
            unresolved+=sent+"\n"; dropped++;
            printf("退避    : %s\n", sent.c_str());
        }

        if(newline.empty() && !body.empty()) continue;        // 文が全て消えた行は畳む
        out+=indent+newline;
        if(lp<essay.size()) out+='\n';
    }

    Scan after=scan(out);
    char buf[512];
    snprintf(buf,sizeof(buf),"修繕\t弱点 %d/%d → %d/%d\t言い直し=%d\t重複=%d\t退避=%d\n",
             before.weak,before.sentences,after.weak,after.sentences,fixed,dup,dropped);
    printf("%s",buf);

    if(!out.empty() && out==essay){ printf("直すところはない\n"); return 0; }

    // 初回だけ原本を残す (以降の実行では書き換えない)
    if(!fopen("essay.txt.bak","rb")){
        write_file("essay.txt.bak",essay);
    }
    write_file("essay.txt",out);
    if(!unresolved.empty()) append_file("未解決.tsv",unresolved);
    append_file("mend_log.txt",buf);
    return 0;
}
