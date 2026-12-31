// logscan.cpp — ログ分析エンジン (log.tsv を読んで、次に繋げる)
//
// 文脈エンジン (webfetch) と思考エンジン (essay) は**必要なときだけ**
// log.tsv に 1 行 1 事実で書く: 時刻 \t 出元 \t 事象 \t 内容。
// うまくいったことは書かれない。この分析エンジンはそのログを読み、
//   1. 素の日本語の文で何が起きたかを stderr に出す
//   2. 「情報が手に入らなかった語」を次の queries.rest に繋ぐ
//      (別の検索源で再度試させる — 巡が進めば他の源で取れる)
// をする。判定の実装はここ 1 か所。loop_plan.txt の 1 行 logscan で
// 巡に入る。
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "hexio.hpp"
#include "query_rest.hpp"
using namespace std;

int main(){
    vector<string> kinds={"取得できず","実質不足","語が本文になし","文脈の採用を見送った"};
    // 語ごとに最後の事象を覚える (queries.rest に繋げる用)
    map<string,string> term_kind;
    int nlog=0;
    {   FILE* f=fopen("log.tsv","rb");
        if(f){
            char buf[8192];
            while(fgets(buf,sizeof(buf),f)){
                string l(buf);
                while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
                if(l.empty()) continue;
                // 時刻 \t 出元 \t 事象 \t 内容
                size_t t1=l.find('\t'); if(t1==string::npos) continue;
                size_t t2=l.find('\t',t1+1); if(t2==string::npos) continue;
                size_t t3=l.find('\t',t2+1); if(t3==string::npos) continue;
                string src=l.substr(t1+1,t2-t1-1);
                string kind=l.substr(t2+1,t3-t2-1);
                string detail=l.substr(t3+1);
                nlog++;
                // **取得失敗系の行だけ**を語として拾う (それ以外の行 — 実行の
                // 記録や URL で始まる行 — を語と混ぜると、次の検索に自分の
                // 名前や URL を調べさせることになる。実動作で起きた無駄)
                bool failure=false;
                for(const auto& k:kinds) if(kind==k){ failure=true; break; }
                if(!failure) continue;
                // 内容の先頭語 (語\URL\文脈…の 語) を取り出す
                size_t sp=detail.find(' ');
                string term=(sp==string::npos)?detail:detail.substr(0,sp);
                if(term.empty()||term.size()>40) continue;
                if(term.compare(0,4,"http")==0) continue;   // URL は語ではない
                term_kind[term]=kind;
            }
            fclose(f);
        } }
    if(nlog==0){ std::fprintf(stderr,"ログに問題はなかった。\n"); return 0; }

    // 素の日本語でまとめる (必要なときだけ: 問題があったときだけここへ来る)
    map<string,int> by_kind;
    for(const auto& kv:term_kind) by_kind[kv.second]++;
    for(const auto& kv:by_kind)
        std::fprintf(stderr,"%s が %d 件あった。\n",kv.first.c_str(),kv.second);

    // 繋ぐ: 手に入らなかった語を次の queries.rest に**追記**する (最大 3 語)。
    // 繋ぐべき語がないときは queries.rest に**触らない** (essay が自分で
    // 選んだ次の語を消さないため。空で上書きするのが前版の無駄だった)。
    // 既に queries.rest にある語は追記しない (同じ巡で同じ語を 2 度調べさせない)。
    // 繋ぐ前に既存の語を読んでおく。
    std::set<std::string> queued;
    for(const QueryRest& q:query_rest_read()) queued.insert(q.term);
    int nq=0;
    for(const auto& kv:term_kind){
        if(nq>=3) break;
        if(kv.second=="文脈の採用を見送った") continue;
        if(queued.count(kv.first)) continue;
        if(query_rest_append({kv.first,""})){
            queued.insert(kv.first);
            std::fprintf(stderr,"%s をもう一度調べる語にした。\n",kv.first.c_str());
            nq++;
        }
    }
    if(nq==0) std::fprintf(stderr,"再調査する語はなかった。\n");
    return 0;
}
