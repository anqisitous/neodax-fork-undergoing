// chain.hpp — 文を「語==語==語==…」の鎖に落とす (読む前の単語化)。
//
// なぜ要るか:
//   読む段で全文を理解して待つのは待ち時間になる。取得した時点で、
//   文を distinctive な語彙 4 個くらいでつないだ鎖に落としておく。
//   読む側は鎖同士を比べるだけで、理解なしで済む。
//
//   例: 「ミニ検索エンジンはクロールでシードから同じホストのリンクを
//        深さ 1 でたどる (onion 等の隠蔽系は扱わない)」
//     → ミニ==クロール==リンク==深さ==1==not隠蔽
//
// 鎖の規則 (ここ 1 か所だけ):
//   - ASCII の語 (小文字化) はそのまま
//   - カタカナ語 / 数字 はそのまま
//   - 否定 (〜ない / 禁止 / 扱わない …) は **not〜** にして残す
//     (対偶の検出に使う。否定が消えると意味が反転する)
//   - ひらがなの機能語は捨てる (捨て語の表)
//   - 漢字などの連なりは 2 字ごとに切る
//   - 最大 6 個。鎖が短いほど比べるのが早い
//
// 読む flow:
//   1. 鎖で読む: 検索語の鎖と文の鎖の重なり >= 4 で「読めた」
//   2. 対偶が出た時だけ ちゃんと読む: 同じ語の X と notX が両方
//      見つかったら、その文は鎖だけでは決められない → 全文を読む
#ifndef KOTOBA_CHAIN_HPP
#define KOTOBA_CHAIN_HPP

#include <string>
#include <vector>
#include <set>

// 捨て語 (ひらがなの機能語)。これに載る 2 字組は鎖に入らない。
inline const std::set<std::string>& chain_stopwords(){
    static const std::set<std::string> s = {
        "の","は","を","に","が","で","と","も","から","まで","など","また",
        "する","した","こと","もの","これ","それ","ため","ので","れば","って",
        "れる","られ","です","ます","ない" /* 単独のないは否定の印なので残す */,
        "場合","とき","等","など"
    };
    return s;
}
// 汎用ワード (説明文の枠組み語)。内容が無いので鎖に入れない。
// 「二分探索は対数時間で動作するアルゴリズム」→ アルゴリズム は捨てる。
inline const std::set<std::string>& chain_generic(){
    static const std::set<std::string> s = {
        "アルゴリズム","データ構造","計算機科学","コンピュータ","処理","手続き",
        "実装","方法","手法","もの","こと","動作","機能","構造","手法","場合",
        "以下","次の","この","その","ある","される","行う","用いる","呼ぶ"
    };
    return s;
}
// この連なりが否定を含むか (not を付けるかの判定)
inline bool chain_negative(const std::string& mb){
    return mb.find("ない")!=std::string::npos
        || mb.find("禁止")!=std::string::npos
        || mb.find("扱わ")!=std::string::npos
        || mb.find("飛ば")!=std::string::npos
        || mb.find("除く")!=std::string::npos;
}
// 1 バイト目から UTF-8 の 1 文字の長さ
inline int chain_clen(unsigned char c){ return c<0x80?1:((c&0x20)?3:2); }
// 次の 1 文字の長さ
inline int chain_clen_at(const std::string& s,size_t i){
    return chain_clen((unsigned char)s[i]);
}

// 1 文から鎖を作る。distinctive な語を最大 6 個、== でつないで返す。
inline std::string chain_of(const std::string& sentence){
    std::vector<std::string> out;
    std::string word;   // ASCII 語 (小文字化)
    std::vector<std::string> mb;   // マルチバイトの 2 字組 (準備) → まとめて選ぶ
    // 1 字の ASCII (a, b, c…) は断片なので語にしない (2 字以上だけ鎖に入れる)
    auto flush_word=[&]{
        if(word.size()>=2) out.push_back(word);
        word.clear();
    };
    // マルチバイトの連なりを語の単位で切って鎖に入れる:
    //   ひらがな = 区切り (機能語なので捨てる)
    //   漢字の連なり = 1 語 (最大 6 字) / カタカナの連なり = 1 語
    //   汎用語 (アルゴリズム等) と捨て語は鎖に入れない
    //   否定 (ない/禁止) の直前の語にだけ not を付ける
    auto flush_mb=[&](const std::string& run){
        if(run.empty()) return;
        // 否定の語の位置 (バイト) を集める
        std::vector<size_t> negpos;
        for(const std::string& m:{"ない","禁止"}){
            size_t p=0;
            while((p=run.find(m,p))!=std::string::npos){
                negpos.push_back(p); p+=m.size();
            }
        }
        std::size_t i=0;
        while(i<run.size()){
            unsigned char c=(unsigned char)run[i];
            const int len=chain_clen(c);
            std::string ch=run.substr(i,(std::size_t)len);
            const bool hira = ch.size()==3 && (unsigned char)ch[0]==0xE3 &&
                (unsigned char)ch[1]==0x81;
            const bool kata = ch.size()==3 && (unsigned char)ch[0]==0xE3 &&
                (unsigned char)ch[1]>=0x82 && (unsigned char)ch[1]<=0x83;
            if(hira){ i+=(std::size_t)len; continue; }   /* 区切り */
            // 連なりを集める (カタカナ/漢字を混ぜない)
            const bool cls = kata;   // true=カタカナ連なり, false=漢字連なり
            std::string w; size_t end=i;
            while(end<run.size()){
                unsigned char c2=(unsigned char)run[end];
                if(c2<0x80) break;
                int l2=chain_clen(c2);
                std::string ch2=run.substr(end,(std::size_t)l2);
                if((unsigned char)ch2[0]==0xE3&&(unsigned char)ch2[1]==0x81) break; /* かな */
                const bool kata2=(unsigned char)ch2[0]==0xE3&&(unsigned char)ch2[1]>=0x82
                     &&(unsigned char)ch2[1]<=0x83;
                const bool kanji2=(unsigned char)ch2[0]>=0xE4&&(unsigned char)ch2[0]<=0xE9
                     &&ch2.size()==3;
                /* 記号 (（、・ など) はどちらの連なりでもない → 区切り */
                if(cls){ if(!kata2) break; }
                else   { if(!kanji2) break; }
                if(w.size()>=18) break;   /* 6 字で打ち切り */
                w+=ch2; end+=(std::size_t)l2;
            }
            if(w.empty()){ i+=(std::size_t)len; continue; }   /* 記号は 1 字進める (無限ループ防止) */
            i=end;
            if(w.size()<=3) continue;   /* 日本語 1 字 (3 バイト) は断片なので鎖に入れない */
            if(chain_generic().count(w)||chain_stopwords().count(w)) continue;
            bool neg=false;
            for(size_t np:negpos)
                if(np>=end && np-end<=3){ neg=true; break; }   /* 直後にない */
            out.push_back(neg?"not"+w:w);
        }
    };
    std::string run;
    for(size_t i=0;i<sentence.size();){
        unsigned char c=(unsigned char)sentence[i];
        if((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'||c=='='||c=='.'){
            flush_mb(run); run.clear();   /* ASCII は 1 語に溜める (1 字で切らない) */
            word+=(char)(c>='A'&&c<='Z'?c+32:c); i++;
        }else if(c>='A'&&c<='Z'){ flush_mb(run); run.clear(); flush_word();
            word+=(char)(c+32); i++; }
        else if(c>=0x80){
            flush_word();
            int len=chain_clen(c);
            run+=sentence.substr(i,(size_t)len); i+=(size_t)len;
        }else{   // 句読点・空白・記号 = 区切り
            flush_mb(run); run.clear(); flush_word(); i++;
        }
        if(out.size()>=6){ flush_mb(run); run.clear(); break; }
    }
    flush_mb(run); flush_word();
    // == でつなぐ (鎖そのものが読む単位)
    std::string o;
    for(size_t i=0;i<out.size();++i){ if(i) o+="=="; o+=out[i]; }
    return o;
}

// 鎖を語に割って返す (比べる用)
inline std::vector<std::string> chain_split(const std::string& chain){
    std::vector<std::string> out; size_t p=0;
    while(p<chain.size()){
        size_t e=chain.find("==",p);
        if(e==std::string::npos){ out.push_back(chain.substr(p)); break; }
        out.push_back(chain.substr(p,e-p)); p=e+2;
    }
    return out;
}
// 2 本の鎖の重なり (語の一致数)
inline int chain_overlap(const std::string& a,const std::string& b){
    auto ascii_only=[](const std::string& t){
        for(unsigned char c:t) if(c>=0x80) return false;
        return true; };
    auto va=chain_split(a),vb=chain_split(b);
    int n=0;
    for(const auto& x:va)
        for(const auto& y:vb){
            const bool hit = x==y
                || (!ascii_only(x)&&!ascii_only(y)
                    && (x.find(y)!=std::string::npos||y.find(x)!=std::string::npos));
            /* 完全一致 (語そのもの) は重み 2、部分一致 (語の一部) は重み 1 */
            if(hit){ n+=x==y?2:1; break; }
        }
    return n;
}
// 対偶の検出: 鎖の集合の中に、同じ語の X と notX が両方あるか。
// あるとき、その語を返す (鎖だけでは決められない → ちゃんと読む対象)。
// 対偶が 1 つもなければ空文字 (全文を読まなくてよい)。
inline std::string chain_contrapositive(const std::vector<std::string>& chains){
    std::set<std::string> pos,neg;
    for(const auto& c:chains)
        for(const auto& t:chain_split(c)){
            if(t.compare(0,3,"not")==0&&t.size()>3) neg.insert(t.substr(3));
            else if(t!="not") pos.insert(t);
        }
    for(const auto& t:neg) if(pos.count(t)) return t;
    return "";
}

#endif
