// vibecoder.cpp — 要件受付 → web 調査までの前半を 1 本にした運び屋。
//
// 役割: 要件文 (ファイル) から調べたい語を取り出し、queries.tsv にして
//       同じディレクトリの webfetch (取得器, curl の簡潔版) を
//       呼んで context.tsv (語/出典/文脈/選択根拠) を落とさせる。
//       **解釈はしない**。文脈をどう使うか (spec を書くか) は後段が読む。
//
// 使い方:
//   ./vibecoder <要件ファイル> [語...]
//     要件ファイル: UTF-8 テキスト。`語<TAB>単語` の行はその語を優先。
//                   それ以外の行からは自動で語を取り出す。
//     [語...]      : 引数で語を直接渡す (自動抽出を上書き)。
//     語の上限は 3 (webfetch が 1 語あたり複数ページを取り、遅いため)。
//
// 出力 (1 行 = 1 単位, TAB 区切り):
//   terms.tsv   語 \t 出現数                (取り出した語の内訳)
//   queries.tsv 語 [\t URL]                 (webfetch への依頼)
//   run.tsv     段 \t 語 \t 結果 \t 値      (各段の結果。後から検査できる)
//   context.tsv 語 \t 出典URL \t 文脈 \t 選択理由  (webfetch が書く)
//
// ビルド: Makefile を使う (webfetch も同じ Makefile で焼く)。
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <set>
#include <string>
#include <vector>

using std::string;
using std::vector;

static string tsv_escape(string s){
    string out;
    for(char c:s){
        if(c=='\n'){ out+="\\n"; continue; }
        if(c=='\t'){ out+="\\t"; continue; }
        out+=c;
    }
    return out;
}

// UTF-8 の 1 字のバイト数
static int u8len(unsigned char c){
    return c<0x80?1:(c<0xE0?2:(c<0xF0?3:4));
}

// 段の結果を run.tsv に 1 行で落とす
static void run_line(FILE* f,const string& stage,const string& term,
                     const string& verdict,const string& value){
    if(f) std::fprintf(f,"%s\t%s\t%s\t%s\n",
        stage.c_str(),term.c_str(),verdict.c_str(),tsv_escape(value).c_str());
}

// 語として数えない語 (無難な常用語の最低限の除け)
static bool stopword(const string& w){
    static const char* stops[]={
        "the","and","for","with","from","that","this","file","input",
        "output","using","used","when","then","must","should","have",
        "std","int","char","void","auto","cpp","tsv","tab","tmp","bin",
        "です","ます","する","こと","もの","ため","から","また","それ",
        "これ","など","よう","あり","ない","する"};
    for(const char* s:stops) if(w==s) return true;
    return false;
}

// 要件文から語を取り出す。
//   ASCII: 3 文字以上の英数字列 (出現数つき)。
//   日本語: 句読点・空白・ASCII 記号で切った連なり (2 字以上)。
// 行指向: 1 語 1 行、語の位置で意味が決まる (1 列目=語, 2 列目=出現数)。
static vector<std::pair<string,int>> extract_terms(const string& text){
    std::map<string,int> count;   // 見つけた順を保たないが、後で数で並べる
    std::set<string> order;
    size_t i=0;
    while(i<text.size()){
        unsigned char c=(unsigned char)text[i];
        if(c<0x80&&(isalpha(c)||c=='_')){
            size_t j=i;
            while(j<text.size()){
                unsigned char d=(unsigned char)text[j];
                if(isalnum(d)||d=='_') j++; else break;
            }
            string w=text.substr(i,j-i);
            // 先頭の _ を落とす
            while(!w.empty()&&w[0]=='_') w.erase(w.begin());
            if(w.size()>=3&&!stopword(w)){ count[w]++; order.insert(w); }
            i=j; continue;
        }
        if(c>=0x80){   // 日本語などの連なり
            size_t j=i; size_t chars=0;
            while(j<text.size()){
                unsigned char d=(unsigned char)text[j];
                if(d<0x80) break;
                // UTF-8 の 1 字進む
                j+=u8len(d); chars++;
            }
            if(chars>=2){
                string w=text.substr(i,j-i);
                if(!stopword(w)){ count[w]++; order.insert(w); }
            }
            i=j; continue;
        }
        i++;
    }
    vector<std::pair<string,int>> v(count.begin(),count.end());
    // 出現数が多い語を先に (同数は辞書順で決め打ち)
    std::stable_sort(v.begin(),v.end(),
        [](const std::pair<string,int>&a,const std::pair<string,int>&b){
            return a.second>b.second;
        });
    return v;
}

int main(int argc,char** argv){
    if(argc<2){
        std::fprintf(stderr,
            "vibecoder: 使い方 ./vibecoder <要件ファイル> [語...]\n"
            "  要件ファイルから語を取り出し queries.tsv を書き、\n"
            "  webfetch を呼んで context.tsv (語/出典/文脈/根拠) を落とす。\n");
        return 2;
    }
    // 要件を読む
    string req;
    { FILE* f=fopen(argv[1],"rb");
      if(!f){ std::fprintf(stderr,"vibecoder: 要件ファイル %s を開けない\n",argv[1]); return 2; }
      char buf[65536]; size_t n;
      while((n=fread(buf,1,sizeof(buf),f))>0) req.append(buf,n);
      fclose(f); }

    vector<string> terms;
    FILE* runf=fopen("run.tsv","ab");
    if(!runf){ std::fprintf(stderr,"vibecoder: run.tsv を開けない (カレントディレクトリで実行せよ)\n"); return 2; }

    // 段 1: 語の取り出し
    if(argc>2){   // 引数の語を優先 (書き手が知っている語をそのまま渡せる)
        for(int k=2;k<argc&&terms.size()<3;k++) terms.push_back(argv[k]);
        run_line(runf,"terms","(引数)","manual",
            "引数で "+std::to_string(argc-2)+" 語渡された");
    }else{
        auto found=extract_terms(req);
        { FILE* tf=fopen("terms.tsv","wb");
          for(const auto& t:found){
              if(tf) std::fprintf(tf,"%s\t%d\n",t.first.c_str(),t.second);
          }
          if(tf) fclose(tf); }
        for(const auto& t:found){
            if(terms.size()>=3) break;   // webfetch は遅いので 3 語で打ち切る
            terms.push_back(t.first);
        }
        run_line(runf,"terms","(抽出)","auto",
            "要件から "+std::to_string(found.size())+" 語見つけ、上位 "
            +std::to_string(terms.size())+" 語を使う (terms.tsv に内訳)");
    }
    if(terms.empty()){
        run_line(runf,"terms","(抽出)","fail","語が取り出せなかった");
        fclose(runf);
        std::fprintf(stderr,"vibecoder: 語が取り出せなかった (語を引数で渡せば続けられる)\n");
        return 1;
    }

    // 段 2: queries.tsv (1 行 = 1 語)
    { FILE* qf=fopen("queries.tsv","wb");
      if(!qf){ std::fprintf(stderr,"vibecoder: queries.tsv を開けない\n"); return 2; }
      for(const auto& t:terms) std::fprintf(qf,"%s\n",t.c_str());
      fclose(qf); }
    run_line(runf,"query","(依頼)","written",
        "queries.tsv に "+std::to_string(terms.size())+" 語");

    // 段 3: webfetch を呼ぶ (同じディレクトリの取得器。解釈はしない)
    std::time_t t0=std::time(nullptr);
    int rc=std::system("./webfetch");
    long took=(long)(std::time(nullptr)-t0);
    if(rc!=0){
        run_line(runf,"fetch","(webfetch)","fail",
            "webfetch が rc="+std::to_string(rc)+" で終わった (curl があるか確認せよ)");
        fclose(runf);
        return 1;
    }
    run_line(runf,"fetch","(webfetch)","ok",
        "所要 "+std::to_string(took)+"s");

    // 段 4: context.tsv を読んで、語ごとの結果を run.tsv に写す
    int got=0,miss=0;
    { FILE* cf=fopen("context.tsv","rb");
      if(cf){
          char line[200000];
          while(fgets(line,sizeof(line),cf)){
              size_t L=strlen(line); while(L&&(line[L-1]=='\n'||line[L-1]=='\r')) line[--L]=0;
              char* tab1=(char*)memchr(line,'\t',L);
              if(!tab1) continue;
              string term(line,tab1-line);
              char* tab2=(char*)memchr(tab1+1,'\t',L-(tab1-line)-1);
              string src=tab2?string(tab1+1,tab2-tab1-1):string(tab1+1);
              string why=(tab2&&memchr(tab2+1,'\t',L-(tab2-line)-1))?"":"(根拠なし)";
              // 根拠は 4 列目。末尾にある
              char* last=(char*)line+L;
              char* p=(char*)line; char* why_p=nullptr;
              while((p=(char*)memchr(p,'\t',last-p))!=nullptr){ why_p=p; p++; }
              if(why_p) why=string(why_p+1,last-why_p-1);
              run_line(runf,"context",term,"ok","出典="+src+" 根拠="+why);
              got++;
          }
          fclose(cf);
      } }
    if(got==0){
        run_line(runf,"context","(全部)","fail",
            "context.tsv に 1 件も入っていない (ネット断か語が悪い)");
        miss=1;
    }
    fclose(runf);
    std::printf("vibecoder: 文脈 %d 件 (失敗 %d)。context.tsv / run.tsv を見よ\n",got,miss);
    return got>0?0:1;
}
