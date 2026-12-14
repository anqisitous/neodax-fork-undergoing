// essay.cpp — 単体の論述生成器。vibe なしで 1 回のコンパイルで回る。
// 構成: fetch(キャッシュ付き) → 助詞セグ(助詞保持) → 文法規則学習(文末形/助詞接続)
//       → 文節遷移の探索木 → interest スコアで種を選び → ビームで文を閉じる。
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

using std::string;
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

int main(){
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
    {   // then/now: 取ったコーパスを保存し、次回は再取得しない
        FILE* of=fopen("corpus_cpp.txt","wb");
        if(of){ fwrite(body.data(),1,body.size(),of); fclose(of); } }

    // ---- 助詞セグ (助詞保持) ----
    const vector<string> joshi={"において","について","によって","としては","ならば","までも",
        "の","に","へ","を","が","は","で","と","も","や","か","から","より","って","ば","ね","よ","として"};
    const string kutouten="。！？!?\n\r";
    vector<vector<Clause>> sents;
    {
        vector<Clause> cur; string word;
        auto flush_word=[&]{ if(!word.empty()){ cur.push_back({word,""}); word.clear(); } };
        auto flush_sent=[&]{ flush_word(); if(!cur.empty()){ sents.push_back(cur); cur.clear(); } };
        size_t i=0;
        while(i<body.size()){
            int len=u8len((unsigned char)body[i]);
            string ch=body.substr(i,len);
            if(kutouten.find(ch)!=string::npos){ flush_sent(); i+=len; continue; }
            if(ch=="、"){ flush_word(); i+=len; continue; }
            bool hit=false;
            for(const auto& j:joshi){
                if(i+j.size()<=body.size() && body.compare(i,j.size(),j)==0){
                    // 誤分割の防止: 直前が漢字の「でき/そう/よう」の続きなら助詞とみなさない
                    if(j=="で" && i+j.size()+3<=body.size() && body.compare(i+j.size(),3,"き")==0){ }
                    else {
                    flush_word();
                    if(!cur.empty()) cur.back().joshi=j;
                    i+=j.size(); hit=true; break; } } }
            if(!hit){ if((unsigned char)ch[0]>=33) word+=ch; i+=len; }
        }
        flush_sent();
    }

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
    for(const auto& s:sents){
        if(s.empty()||ja_ratio(s)<0.08) continue;
        endings.insert(s.back().text);
        start_count[s.front().text]++;
        for(size_t i=0;i+1<s.size();i++){
            ctrans[s[i].text][s[i+1].text]++;
            if(!s[i].joshi.empty()) cjoshi[s[i].text][s[i].joshi]++;
        }
    }
    // 文末になりやすい語尾 (規則): る/た/だ/い/う/す/れ/ます/ない
    auto good_ending=[&](const Clause& c){
        if(endings.count(c.text)) return true;
        string t=c.text.size()?c.text.substr(c.text.size()-u8len((unsigned char)c.text.back())):"";
        return t=="る"||t=="た"||t=="だ"||t=="い"||t=="う"||t=="す"||t=="れ"||(c.text.size()>=4 && (c.text.compare(c.text.size()-6,6,"ます")==0||c.text.compare(c.text.size()-6,6,"ない")==0));
    };

    // ---- interest: vector 話題から興味対象を scoing (数字/単位/技術語/比較) ----
    std::map<string,string> term_expl;   // 用語 -> 説明 (terms.tsv)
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
    std::sort(seeds.begin(),seeds.end(),[](auto&a,auto&b){return a.first>b.first;});

    // ---- 生成: 文節レベルのビーム (文法規則で文を閉じる) ----
    auto best_joshi=[&](const string& k)->string{
        auto it=cjoshi.find(k);
        if(it==cjoshi.end()||it->second.empty()) return "";
        string bj; int bc=-1;
        for(const auto& kv:it->second) if(kv.second>bc){ bc=kv.second; bj=kv.first; }
        return bj; };
    auto gen_sentence=[&](const string& seed,int maxcl)->string{
        string cur=seed, out=seed;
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
            string j=best_joshi(cur);
            if(!j.empty() && d+1<maxcl) out+=j;
            out+=best.second;
            cur=best.second;
        }
        return out+"。"; };

    // 論述: interest 上位の種から 6 文
    string essay;
    std::set<string> used;
    int made=0;
    for(const auto& sp:seeds){
        if(made>=6) break;
        if(used.count(sp.second)) continue;
        used.insert(sp.second);
        string sent=gen_sentence(sp.second,4);
        if(sent.size()>sp.second.size()+2){ essay+=sent+"\n"; made++; }
    }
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
                string note="　※"+term+"とは: "+term_expl[term]+"\n";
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
    printf("%s\n",essay.c_str());
    FILE* ef=fopen("essay.txt","wb");
    if(ef){ fwrite(essay.data(),1,essay.size(),ef); fclose(ef); }
    return 0;
}
