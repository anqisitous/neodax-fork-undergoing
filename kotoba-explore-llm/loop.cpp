// loop.cpp — 自律コーダーの駆動器 (1 行 1 コマンドの版ファイルを実行するだけ)
//
// **実行経路は増やさない**。この実行器は自分では何も解釈せず、
// 版ファイル (loop_plan.txt) の各行を既存のバイナリ (webfetch / essay /
// think) にそのまま渡す。neodax の nx_cmd と同じ形:
//
//   loop_plan.txt の形 (1 行 1 コマンド, # で始まる行は注釈):
//     #回数 3        ← 省略時は 1 回。版ファイル全体を N 回繰り返す
//     essay          ← essay が interest から queries.tsv を自分で書く
//     webfetch       ← webfetch が queries.tsv の語を取得し context.tsv へ
//     essay          ← essay が文脈を精査 (セグ木) して学習する
//     think          ← 読み替え判定 (文脈を判定材料に足す)
//     stop           ← ここで止める
//
// ログは素の日本語の短い文だけ (分析で読む用)。語をどこから拾うか
// (queries.tsv) と結果をどう使うか (context.tsv) は**データ**で決まる。
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <atomic>
#include <future>
#include <mutex>
#include <fstream>
#include <string>
#include <vector>
#include "logfmt.hpp"

// コマンド名 → 短い日本語の説明 (ログはこれだけ出る)
static const char* describe(const std::string& cmd){
    if(cmd=="webfetch") return "ウェブから調べる";
    if(cmd=="essay")    return "文章を書いて次に調べる語を決める";
    if(cmd=="think")    return "読み替えを考える";
    if(cmd=="logscan")  return "ログを読んで次に繋げる";
    return cmd.c_str();
}

static int run(const std::string& cmd){
    std::string c="./"+cmd+" > /dev/null 2>> loop_err.txt";
    return std::system(c.c_str());
}

// デバッグ: 各コマンドの後でログ (loop_err.txt) を読み、最後の行を
// 素の日本語のまま短く出す。壊れたときの切り分けに使う。
static void report_log(long& prev){
    FILE* f=fopen("loop_err.txt","rb");
    if(!f) return;
    fseek(f,0,SEEK_END); long sz=ftell(f);
    long from=(prev<sz)?prev:0;
    fseek(f,from,SEEK_SET);
    std::vector<std::string> fresh;
    char buf[4096];
    while(fgets(buf,sizeof(buf),f)){
        std::string l(buf);
        while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
        if(!l.empty()) fresh.push_back(l);
    }
    fclose(f);
    prev=sz;
    for(size_t i=(fresh.size()>3)?fresh.size()-3:0;i<fresh.size();i++)
        std::fprintf(stderr,"　ログ: %s\n",fresh[i].c_str());
}

int main(){
    // 版ファイルは loop_plan.txt 1 か所。無ければ既定の版を書く
    FILE* f=fopen("loop_plan.txt","rb");
    if(!f){
        f=fopen("loop_plan.txt","wb");
        if(!f){ std::fprintf(stderr,"loop_plan.txt を開けない\n"); return 2; }
        std::fprintf(f,
            "#回数 2\n"
            "essay\n"
            "webfetch\n"
            "logscan\n"
            "essay ?queries\n"
            "think\n");
        fclose(f);
        f=fopen("loop_plan.txt","rb");
    }
    std::vector<std::string> lines;
    int rounds=1;
    long killtime_ms=3000;   // **killtime**: 全体の締め切り (既定 3 秒)
    {   char buf[4096];
        while(fgets(buf,sizeof(buf),f)){
            std::string l(buf);
            while(!l.empty()&&(l.back()=='\n'||l.back()=='\r')) l.pop_back();
            if(l.empty()) continue;
            if(l.compare(0,9,"#回数 ")==0){ rounds=atoi(l.c_str()+9); continue; }
            if(l.compare(0,10,"#killtime ")==0){ killtime_ms=atol(l.c_str()+10); continue; }
            if(l[0]=='#') continue;
            lines.push_back(l);
        }
        fclose(f); }
    // 条件付きコマンド: 「essay ?queries」は queries.tsv が**空のときだけ**
    // 実行する。文脈が既にあり調べる語が残っている巡では essay を回さない
    // (毎回書くのは無駄)。「?」は条件の印で、語の位置で意味が決まる。
    auto want=[&](const std::string& l)->bool{
        size_t q=l.find(" ?queries");
        if(q==std::string::npos) return true;
        std::ifstream f("queries.tsv");
        std::string first;
        return !f || !(std::getline(f,first)) || first.empty();
    };
    // 処理の順番と時間を機械ログ (log.tsv) に残す。整形 (単位・文末・4 列の
    // 形) は logfmt.hpp の log_fact が担い、ここは事実 (主語と数値) を渡すだけ。
    auto epoch_ms=[]()->long long{
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC,&ts);
        return (long long)ts.tv_sec*1000+ts.tv_nsec/1000000; };
    auto mlog=[&](const std::string& cmd,const std::string& sentence){
        log_fact("loop",cmd+" の実行",sentence); };
    long prev=0;
    long long t_start=epoch_ms();
    std::atomic<bool> killed{false};
    std::mutex log_mutex;

    for(int r=0;r<rounds&&!killed.load();r++){
        // order は複数の非同期タスクから更新されるため atomic にする
        std::atomic<int> order{0};
        std::vector<std::future<void>> tasks;

        for(const auto& l:lines){
            std::string cmd=l.substr(0,l.find(" ?queries"));
            if(cmd=="stop") break;
            if(!want(l)) continue;

            if(killed.load()) break;

            // 起動側でも確認し、期限切れ後に不要な async を増やさない
            long long remain=killtime_ms-(epoch_ms()-t_start);
            if(remain<=200){
                bool expected=false;
                if(killed.compare_exchange_strong(expected,true)){
                    std::lock_guard<std::mutex> lock(log_mutex);
                    std::fprintf(stderr,"killtime を過ぎたので止める。\n");
                    log_fact("loop","loop の killtime",
                        "killtime "+jp_ms(killtime_ms)+"を過ぎたので、"
                        +std::to_string(r+1)+" 巡目の "+cmd
                        +" を実行せずに止まった");
                }
                break;
            }

            // 番号の採番は atomic。各 async タスクが独立して killtime を再確認する
            const int task_order=order.fetch_add(1)+1;
            tasks.emplace_back(std::async(std::launch::async,
                [&, cmd, round=r+1, task_order](){
                    if(killed.load()) return;

                    // スレッドの実行開始時点で残り時間を再計算する
                    const long long child_remain=
                        killtime_ms-(epoch_ms()-t_start);
                    if(child_remain<=200){
                        bool expected=false;
                        if(killed.compare_exchange_strong(expected,true)){
                            std::lock_guard<std::mutex> lock(log_mutex);
                            std::fprintf(stderr,"killtime を過ぎたので止める。\n");
                            log_fact("loop","loop の killtime",
                                "killtime "+jp_ms(killtime_ms)+"を過ぎたので、"
                                +std::to_string(round)+" 巡目 "
                                +std::to_string(task_order)+" 番目の "
                                +cmd+" を実行せずに止まった");
                        }
                        return;
                    }

                    const long long s0=epoch_ms();
                    {
                        std::lock_guard<std::mutex> lock(log_mutex);
                        std::fprintf(stderr,"%d 巡目: %s。\n",
                                     round,describe(cmd));
                    }

                    // setenv はプロセス全体の環境を変更するため並列実行では使わず、
                    // webfetch の子プロセスにだけ予算を渡す
                    int rc;
                    if(cmd=="webfetch"){
                        const std::string budget=std::to_string(child_remain);
                        const std::string command=
                            "WEBFETCH_BUDGET_MS="+budget+
                            " ./"+cmd+" > /dev/null 2>> loop_err.txt";
                        rc=std::system(command.c_str());
                    }else{
                        rc=run(cmd);
                    }

                    const long long ms=epoch_ms()-s0;
                    std::lock_guard<std::mutex> lock(log_mutex);
                    log_fact("loop",cmd+" の実行",
                        cmd+" の "+std::to_string(round)+" 巡目 "
                        +std::to_string(task_order)
                        +" 番目の実行が終わった。"+jp_ms(ms)
                        +"掛かり、戻り値は "+std::to_string(rc)+" だった");
                    report_log(prev);
                    if(rc!=0)
                        std::fprintf(stderr,
                            "%s が動かなかった。上のログを見る。\n",
                            cmd.c_str());
                }));
        }

        // その巡で起動した全タスクの完了を待ってから次の巡へ進む
        for(auto& task:tasks) task.get();
    }
    log_fact("loop","loop の巡が終わった",
        "loop の巡が終わった。"+jp_ms(epoch_ms()-t_start)+"掛かった"
        +(killed.load()?" (killtime で打ち切り)":""));
    std::fprintf(stderr,"終わり。\n");
    return 0;
}
