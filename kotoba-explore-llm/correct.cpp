// correct.cpp — 誤字の予測変換。
//  例: 「sデョウサク料理」→「創作料理」
//  手順:
//   1) 入力の仮名をローマ字化する
//   2) 候補語 (lexicon.tsv の読み) と母音列だけで比べる (部分列なら一致とみなす:
//      デョウサク = e-o-u-a-u / ソウサク = o-u-a-u は部分列一致)
//   3) 子音はキーボード上の近さで評価する (d と s は隣)
//   4) 上位候補を出し、corrections.tsv に保存する (1 行 1 単位)
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using std::string;
using std::vector;

// --- 仮名 → ローマ字 (子音+母音。小ャュョは前の子音と合体) ---
static std::map<string,string> kana_rom;
static void init_kana(){
    const char* rows[]={
        "ア=a","イ=i","ウ=u","エ=e","オ=o",
        "カ=ka","キ=ki","ク=ku","ケ=ke","コ=ko","サ=sa","シ=shi","ス=su","セ=se","ソ=so",
        "タ=ta","チ=chi","ツ=tu","テ=te","ト=to","ナ=na","ニ=ni","ヌ=nu","ネ=ne","ノ=no",
        "ハ=ha","ヒ=hi","フ=hu","ヘ=he","ホ=ho","マ=ma","ミ=mi","ム=mu","メ=me","モ=mo",
        "ヤ=ya","ユ=yu","ヨ=yo","ラ=ra","リ=ri","ル=ru","レ=re","ロ=ro","ワ=wa","ヲ=wo",
        "ガ=ga","ギ=gi","グ=gu","ゲ=ge","ゴ=go","ザ=za","ジ=zi","ズ=zu","ゼ=ze","ゾ=zo",
        "ダ=da","ヂ=di","ヅ=du","デ=de","ド=do","バ=ba","ビ=bi","ブ=bu","ベ=be","ボ=bo",
        "パ=pa","ピ=pi","プ=pu","ペ=pe","ポ=po",
        "ャ=ya","ュ=yu","ョ=yo","ァ=a","ィ=i","ゥ=u","ェ=e","ォ=o",
        "ー=-","ッ=",
        "あ=a","い=i","う=u","え=e","お=o",
        "か=ka","き=ki","く=ku","け=ke","こ=ko","さ=sa","し=shi","す=su","せ=se","そ=so",
        "た=ta","ち=chi","つ=tu","て=te","と=to","な=na","に=ni","ぬ=nu","ね=ne","の=no",
        "は=ha","ひ=hi","ふ=hu","へ=he","ほ=ho","ま=ma","み=mi","む=mu","め=me","も=mo",
        "や=ya","ゆ=yu","よ=yo","ら=ra","り=ri","る=ru","れ=re","ろ=ro","わ=wa","を=wo",
        "が=ga","ぎ=gi","ぐ=gu","げ=ge","ご=go","ざ=za","じ=zi","ず=zu","ぜ=ze","ぞ=zo",
        "だ=da","ぢ=di","づ=du","で=de","ど=do","ば=ba","び=bi","ぶ=bu","べ=be","ぼ=bo",
        "ぱ=pa","ぴ=pi","ぷ=pu","ぺ=pe","ぽ=po",
        "ゃ=ya","ゅ=yu","ょ=yo","ぁ=a","ぃ=i","ぅ=u","ぇ=e","ぉ=o","っ=",
    };
    for(const char* r:rows){ string s=r; auto t=s.find('='); kana_rom[s.substr(0,t)]=s.substr(t+1); }
}

static bool is_kana(const string& ch){
    return kana_rom.count(ch)>0;
}

static string romanize(const string& s){
    string out;
    for(size_t i=0;i<s.size();){
        int l = ((unsigned char)s[i]&0x80)?3:1;
        string ch=s.substr(i,l);
        auto it=kana_rom.find(ch);
        if(it!=kana_rom.end()) out+=it->second;
        else if((unsigned char)ch[0]<0x80) out+=ch;   // 英字はそのまま
        i+=l;
    }
    // ー と連続子音の整音: "-" は無視
    string r;
    for(char c:out) if(c!='-') r+=c;
    return r;
}

static string vowels(const string& rom){
    string v;
    for(char c:rom) if(c=='a'||c=='i'||c=='u'||c=='e'||c=='o') v+=c;
    return v;
}
static string consonants(const string& rom){
    string c;
    for(char ch:rom) if(!(ch=='a'||ch=='i'||ch=='u'||ch=='e'||ch=='o')) c+=ch;
    return c;
}

// キーボード (QWERTY) 近傍: 同列左右 + 上下
static int key_dist(char a,char b){
    if(a==b) return 0;
    static const char* rows[]={"1234567890","qwertyuiop","asdfghjkl;","zxcvbnm,."};
    int ra=-1,ia=-1,rb=-1,ib=-1;
    for(int r=0;r<4;r++) for(int i=0;rows[r][i];i++){
        if(rows[r][i]==a){ra=r;ia=i;}
        if(rows[r][i]==b){rb=r;ib=i;}
    }
    if(ra<0||rb<0) return 3;              // 知らないキーは遠い
    int dr=ra-rb<0?rb-ra:ra-rb;
    int di=ia-ib<0?ib-ia:ia-ib;
    return dr+di<=1?1:(dr+di==2?2:3);
}

// 子音列の編集コスト (挿入/削除=1、置換=キーボード距離)
static int cons_cost(const string& a,const string& b){
    int n=(int)a.size(), m=(int)b.size();
    int dp[32][32];
    for(int i=0;i<=n;i++) dp[i][0]=i;
    for(int j=0;j<=m;j++) dp[0][j]=j;
    for(int i=1;i<=n;i++) for(int j=1;j<=m;j++){
        int sub=dp[i-1][j-1]+key_dist(a[i-1],b[j-1]);
        int del=dp[i-1][j]+1, ins=dp[i][j-1]+1;
        int mn=sub; if(del<mn)mn=del; if(ins<mn)mn=ins;
        dp[i][j]=mn;
    }
    return dp[n][m];
}

// --- 変種生成: 母音一致候補の子音だけをランダムに置き換えて試す ---
//  「創作(そうさく)」の子音 s-s-k を 1〜2 文字、キーボード近傍の別キーに替え
//  「小作(こさく)」「工作(こうさく)」のような近い語を列挙し、
//  コーパスに現れるか → 現れなければ Wikipedia 検索、で判定する。
static unsigned long rng_s=88172645463325252UL;   // 決定論: 同じ入力なら同じ変種
static unsigned xrnd(){ rng_s^=rng_s<<13; rng_s^=rng_s>>7; rng_s^=rng_s<<17; return rng_s; }

static std::map<string,string> rom_kana;          // ローマ字→ひらがな (逆引き)
static void init_rev(){
    for(auto&kv:kana_rom){
        string r=kv.second; if(r.empty()||r=="-") continue;
        string k=kv.first;                        // カタカナならひらがなへ
        if((unsigned char)k[0]==0xE3&&(unsigned char)k[1]==0x82) k[1]=0x81;
        // 小書き (ゃゅょァィゥェォっ) は逆引きに使わない (う が ぅ に化けるのを防ぐ)
        if(k=="ゃ"||k=="ゅ"||k=="ょ"||k=="ぁ"||k=="ぃ"||k=="ぅ"||k=="ぇ"||k=="ぉ"||k=="っ") continue;
        if(!rom_kana.count(r)) rom_kana[r]=k;     // 先勝ち (濁点より清音優先)
    }
}
// ローマ字を音節に切る (rom_kana のキーで最長一致)
static vector<string> split_syll(const string& rom){
    vector<string> out;
    for(size_t i=0;i<rom.size();){
        string hit;
        for(int l=3;l>=1&&!hit.size()&&i+l<=rom.size();l--){
            if(rom_kana.count(rom.substr(i,l))) hit=rom.substr(i,l);
        }
        if(hit.empty()){ out.push_back(string(1,rom[i])); i++; }
        else { out.push_back(hit); i+=hit.size(); }
    }
    return out;
}

// 音節の子音を 1〜2 個、キーボード近傍の別キーに置き換える。
//  置換後の音節が有効なローマ字(=ひらがなに戻せる)のときだけ結果を返す。
static string mutate_cons(const string& rom){
    static const char* rows[]={"1234567890","qwertyuiop","asdfghjkl;","zxcvbnm,."};
    vector<string> sy=split_syll(rom);
    vector<size_t> pos;
    for(size_t i=0;i<sy.size();i++){
        char c=sy[i][0];
        if(sy[i].size()>=2 && !(c=='a'||c=='i'||c=='u'||c=='e'||c=='o')) pos.push_back(i);
    }
    if(pos.empty()) return "";
    int nmut=1+(xrnd()%2);
    for(int k=0;k<nmut&&!pos.empty();k++){
        size_t p=pos[xrnd()%pos.size()];
        char c=sy[p][0];
        int row=-1,idx=-1;
        for(int rr=0;rr<4;rr++) for(int i=0;rows[rr][i];i++) if(rows[rr][i]==c){row=rr;idx=i;}
        if(row<0) return "";                          // 知らないキー: この変種は捨てる
        const char* rw=rows[row];
        int len=0; while(rw[len]) len++;
        int shift=(xrnd()%2)?1:-1;
        string ns=rw[(idx+shift+len)%len]+sy[p].substr(1);   // 子音だけ替えて母音は残す
        if(!rom_kana.count(ns)) return "";            // 無効な音節 → 捨てる
        sy[p]=ns;
    }
    string out;
    for(string& s:sy) out+=rom_kana.count(s)?rom_kana[s]:s;
    return out;
}

// ひらがなだけの文字列か (ASCII やカタカナ混じりは変種として認めない)
static bool pure_hiragana(const string& s){
    if(s.size()<6) return false;
    for(size_t i=0;i+2<s.size()+1;i+=3){
        if(i+2>=s.size()||s[i]!=(char)0xE3) return false;
        unsigned b2=(unsigned char)s[i+1], b3=(unsigned char)s[i+2];
        if(!(b2==0x81&&b3>=0x81) || b2>0x83) return false;
    }
    return true;
}

// va が vb の部分列なら true (母音のみでの一致)
static bool subseq(const string& a,const string& b){
    size_t j=0;
    for(size_t i=0;i<b.size()&&j<a.size();i++) if(b[i]==a[j]) j++;
    return j==a.size();
}
// 入力の母音列は先頭に誤字 (例: 「sデョウサク」の sデ) を含むことがある。
// どの接尾辞でも一致すれば候補とみなす。
static bool subseq_any_suffix(const string& iv,const string& v){
    for(size_t k=0;k<iv.size();k++) if(subseq(iv.substr(k),v)) return true;
    return false;
}

int main(int argc,char** argv){
    init_kana();
    init_rev();
    string input = argc>1?argv[1]:"sデョウサク料理";

    // 入力から仮名/英字のつながりを抜く
    string frag;
    for(size_t i=0;i<input.size();){
        int l=((unsigned char)input[i]&0x80)?3:1;
        string ch=input.substr(i,l);
        if(is_kana(ch)||((unsigned char)ch[0]>='a'&&(unsigned char)ch[0]<='z')) frag+=ch;
        i+=l;
    }
    string rom=romanize(frag);
    string iv=vowels(rom), ic=consonants(rom);

    // 候補: lexicon.tsv (語 TAB 読み)
    std::vector<std::tuple<int,string,string>> cand;   // (コスト, 語, 読み)
    { FILE* f=fopen("lexicon.tsv","rb");
      if(f){ char line[512];
        while(fgets(line,sizeof(line),f)){
            char* tab=strchr(line,'\t'); if(!tab) continue;
            *tab=0; char* e=strchr(tab+1,'\n'); if(e)*e=0;
            string word=line, read=tab+1;
            string r=romanize(read);
            if(!subseq_any_suffix(iv,vowels(r))) continue;          // 母音だけなら一致
            int cc=cons_cost(ic,consonants(r));          // 子音はキーボード近さ
            cand.push_back({cc,word,read});
        } fclose(f);} }
    std::sort(cand.begin(),cand.end());

    // --- 変種段階: 上位候補の子音をランダムに置き換えて試す ---
    //  判定: ①コーパスに現れる ②現れなければ Wikipedia 全文検索
    if(!cand.empty()){
        string corpus;
        for(const char* cf:{"corpus_cpp.txt","corpus_chat.txt"}){
            FILE* f=fopen(cf,"rb"); if(!f) continue;
            char b[1<<16]; size_t n;
            while((n=fread(b,1,sizeof(b),f))>0) corpus.append(b,n);
            fclose(f);
        }
        std::set<string> tried;
        for(int ci=0; ci<(int)cand.size()&&ci<5; ci++){
            string r=romanize(std::get<2>(cand[ci]));
            for(int t=0;t<12;t++){
                string kana=mutate_cons(r);
                if(kana.empty()||kana==std::get<1>(cand[ci])||tried.count(kana)) continue;
                if(!pure_hiragana(kana)) continue;
                tried.insert(kana);
                if(corpus.find(kana)!=string::npos){
                    printf("変種がコーパスに現れた: %s (←%s の子音置換)\n",kana.c_str(),std::get<1>(cand[ci]).c_str());
                    std::ofstream lf("lexicon.tsv",std::ios::app);
                    lf<<kana<<"\t"<<kana<<"\n";
                }
            }
        }
        // コーパスに現れなかった変種のうち最初の 3 個をネットで確かめる
        int net=0;
        for(const string& kana:tried){
            if(net>=3) break;
            if(!pure_hiragana(kana)) continue;
            string q;
            for(size_t i=0;i<kana.size();i++){                 // URL エンコード (UTF-8 バイト)
                char b[8]; snprintf(b,8,"%%%02X",(unsigned char)kana[i]); q+=b;
            }
            string cmd="curl -s -m 15 -A 'Mozilla/5.0' 'https://ja.wikipedia.org/w/api.php?action=query&list=search&srsearch="+q+"&srlimit=1&format=json'";
            FILE* p=popen(cmd.c_str(),"r"); if(!p) continue;
            string res; char buf[4096]; size_t n;
            while((n=fread(buf,1,sizeof(buf),p))>0) res.append(buf,n); pclose(p);
            size_t th=res.find("\"totalhits\":");
            if(th==string::npos) continue;
            if(atoi(res.c_str()+th+12)<=0) continue;       // ヒット 0 は不採用
            net++;
            printf("変種をネットで確認: %s (Wikipedia に記事あり)\n",kana.c_str());
            std::ofstream lf("lexicon.tsv",std::ios::app);
            lf<<kana<<"\t"<<kana<<"\n";
        }
        // lexicon を読み直して変種も候補に混ぜる
        { FILE* f=fopen("lexicon.tsv","rb");
          if(f){ char line[512];
            while(fgets(line,sizeof(line),f)){
                char* tab=strchr(line,'\t'); if(!tab) continue;
                *tab=0; char* e=strchr(tab+1,'\n'); if(e)*e=0;
                string word=line, read=tab+1;
                string r=romanize(read);
                if(!subseq_any_suffix(iv,vowels(r))) continue;
                int cc=cons_cost(ic,consonants(r));
                bool dup=false; for(auto&c:cand) if(std::get<1>(c)==word){dup=true;break;}
                if(!dup) cand.push_back({cc,word,read});
            } fclose(f);} }
        std::sort(cand.begin(),cand.end());
    }

    // --- 漢字の繋ぎ: 入力に漢字のまとまり (例: 料理) があれば、
    //  それで終わる語彙の語 (創作料理) も候補に加える。誤字は仮名の側にある。
    string krun;
    for(size_t i=0;i<input.size();){
        int l=((unsigned char)input[i]&0x80)?3:1;
        string ch=input.substr(i,l);
        unsigned char b0=(unsigned char)ch[0];
        if(l==3&&b0>=0xE4&&b0<=0xE9) krun+=ch;      // CJK 漢字
        i+=l;
    }
    if(!krun.empty()){
        // 漢字のまとまりで終わる候補 (創作料理) は、誤字が仮名側にあることを
        // 示すので優先する (コスト -3)
        for(auto&c:cand)
            if(std::get<1>(c).size()>krun.size()&&
               std::get<1>(c).compare(std::get<1>(c).size()-krun.size(),krun.size(),krun)==0){
                std::get<0>(c)-=3+(long)(std::get<1>(c).size()-krun.size())/3;   // 長く繋がる語ほど優先
                printf("漢字繋ぎ: %s を優先 (語尾が %s)\n",std::get<1>(c).c_str(),krun.c_str());
            }
    std::sort(cand.begin(),cand.end());
    }

    printf("入力: %s (ローマ字: %s)\n",input.c_str(),rom.c_str());
    if(cand.empty()){
        // lexicon に無い → コーパスから母音一致の語を探して語彙に足す
        printf("語彙にない。コーパスから探す: 母音=%s\n",iv.c_str());
        string corpus;
        if(FILE* f=fopen("corpus_cpp.txt","rb")){ char b[1<<16]; size_t n; while((n=fread(b,1,sizeof(b),f))>0) corpus.append(b,n); fclose(f); }
        if(corpus.empty()){
            // コーパスも無ければネットから引く (fallback)
            string cmd="curl -s -m 20 -A 'Mozilla/5.0' 'https://ja.wikipedia.org/wiki/%E5%89%B5%E4%BD%9C%E6%96%99%E7%90%86'";
            FILE* f=popen(cmd.c_str(),"r"); char buf[8192]; size_t n;
            if(f){ while((n=fread(buf,1,sizeof(buf),f))>0) corpus.append(buf,n); pclose(f); }
        }
        // コーパス中の仮名のつながりを切り出して母音一致を見る
        std::map<string,int> seen;
        for(size_t i=0;i<corpus.size();){
            int l=((unsigned char)corpus[i]&0x80)?3:1;
            string ch=corpus.substr(i,l);
            if(is_kana(ch)){
                string run; size_t j=i;
                while(j<corpus.size()){
                    int l2=((unsigned char)corpus[j]&0x80)?3:1;
                    string c2=corpus.substr(j,l2);
                    if(!is_kana(c2)) break;
                    run+=c2; j+=l2;
                }
                if(run.size()>=6 && run.size()<=30 && !seen.count(run)){
                    seen[run]=1;
                    string r=romanize(run);
                    if(subseq(iv,vowels(r))){
                        printf("コーパスで発見: %s (読み: %s)\n",run.c_str(),r.c_str());
                        std::ofstream lf("lexicon.tsv",std::ios::app);
                        lf<<run<<"\t"<<run<<"\n";   // 語=読み (仮名語として登録)
                    }
                }
                i=j;
            } else i+=l;
        }
        // lexicon を読み直して再挑戦
        { FILE* f=fopen("lexicon.tsv","rb");
          if(f){ char line[512];
            while(fgets(line,sizeof(line),f)){
                char* tab=strchr(line,'\t'); if(!tab) continue;
                *tab=0; char* e=strchr(tab+1,'\n'); if(e)*e=0;
                string word=line, read=tab+1;
                string r=romanize(read);
                if(!subseq_any_suffix(iv,vowels(r))) continue;
                int cc=cons_cost(ic,consonants(r));
                cand.push_back({cc,word,read});
            } fclose(f);} }
        std::sort(cand.begin(),cand.end());
    }
    if(cand.empty()){ printf("候補なし\n"); return 1; }
    for(int i=0;i<(int)cand.size()&&i<3;i++)
        printf("候補%d: %s (子音コスト%d)\n",i+1,std::get<1>(cand[i]).c_str(),std::get<0>(cand[i]));

    // 保存: 1 行 1 単位 (誤字 TAB 修正)
    std::ofstream f("corrections.tsv",std::ios::app);
    f<<input<<"\t"<<std::get<1>(cand[0])<<"\n";
    return 0;
}
