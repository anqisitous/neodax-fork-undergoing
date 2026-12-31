// loop.cpp — loop_plan.txt のコマンドを記載順に一つずつ実行する。
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <string>
#include <vector>
#include "logfmt.hpp"
#include "query_rest.hpp"

static const char* describe(const std::string& cmd){
    if(cmd=="webfetch") return "ウェブから調べる";
    if(cmd=="essay") return "文章を書いて次に調べる語を決める";
    if(cmd=="think") return "読み替えを考える";
    if(cmd=="logscan") return "ログを読んで次に繋げる";
    return cmd.c_str();
}
static int run(const std::string& cmd,long long budget_ms=-1){
    std::string c;
    if(cmd=="webfetch"&&budget_ms>0)
        c="WEBFETCH_BUDGET_MS="+std::to_string(budget_ms)+" ";
    c+="./"+cmd+" > /dev/null 2>> loop_err.txt";
    return std::system(c.c_str());
}
static void report_log(long& prev){
    FILE* f=fopen("loop_err.txt","rb"); if(!f) return;
    fseek(f,0,SEEK_END); long sz=ftell(f); long from=prev<sz?prev:0;
    fseek(f,from,SEEK_SET); std::vector<std::string> fresh; char buf[4096];
    while(fgets(buf,sizeof(buf),f)){ std::string l(buf);
        while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
        if(!l.empty()) fresh.push_back(l); }
    fclose(f); prev=sz;
    for(size_t i=fresh.size()>3?fresh.size()-3:0;i<fresh.size();i++)
        std::fprintf(stderr,"　ログ: %s\n",fresh[i].c_str());
}
int main(){
    FILE* f=fopen("loop_plan.txt","rb");
    if(!f){ f=fopen("loop_plan.txt","wb");
        if(!f){ std::fprintf(stderr,"loop_plan.txt を開けない\n"); return 2; }
        std::fprintf(f,"#回数 2\nessay\nwebfetch\nlogscan\nessay ?queries\nthink\n");
        fclose(f); f=fopen("loop_plan.txt","rb"); }
    std::vector<std::string> lines; int rounds=1; long killtime_ms=3000;
    { char buf[4096]; while(fgets(buf,sizeof(buf),f)){ std::string l(buf);
        while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
        if(l.empty()) continue;
        if(l.compare(0,9,"#回数 ")==0){ rounds=atoi(l.c_str()+9); continue; }
        if(l.compare(0,10,"#killtime ")==0){ killtime_ms=atol(l.c_str()+10); continue; }
        if(l[0]!='#') lines.push_back(l); } fclose(f); }
    auto epoch_ms=[]()->long long { struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts);
        return (long long)ts.tv_sec*1000+ts.tv_nsec/1000000; };
    long prev=0; const long long t_start=epoch_ms(); bool killed=false;
    for(int r=0;r<rounds&&!killed;r++){
        int order=0;
        for(const auto& line:lines){
            std::string cmd=line.substr(0,line.find(" ?queries"));
            if(cmd=="stop") break;
            if(line.find(" ?queries")!=std::string::npos&&query_rest_read().empty()) continue;
            long long remain=killtime_ms-(epoch_ms()-t_start);
            if(remain<=200){ killed=true; std::fprintf(stderr,"killtime を過ぎたので止める。\n");
                log_fact("loop","loop の killtime","killtime "+jp_ms(killtime_ms)+"を過ぎたので、"
                    +std::to_string(r+1)+" 巡目の "+cmd+" を実行せずに止まった"); break; }
            int task_order=++order; long long s0=epoch_ms();
            std::fprintf(stderr,"%d 巡目: %s。\n",r+1,describe(cmd));
            int rc=run(cmd,remain); long long ms=epoch_ms()-s0;
            log_fact("loop",cmd+" の実行",cmd+" の "+std::to_string(r+1)+" 巡目 "
                +std::to_string(task_order)+" 番目の実行が終わった。"+jp_ms(ms)
                +"掛かり、戻り値は "+std::to_string(rc)+" だった");
            report_log(prev);
            if(rc!=0) std::fprintf(stderr,"%s が動かなかった。上のログを見る。\n",cmd.c_str());
        }
    }
    log_fact("loop","loop の巡が終わった","loop の巡が終わった。"
        +jp_ms(epoch_ms()-t_start)+"掛かった"+(killed?" (killtime で打ち切り)":""));
    std::fprintf(stderr,"終わり。\n"); return 0;
}
