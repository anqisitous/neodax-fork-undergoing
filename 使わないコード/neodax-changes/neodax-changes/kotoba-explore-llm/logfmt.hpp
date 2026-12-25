// logfmt.hpp — ログを機械的に正確な日本語の文に整形する (整形はここ 1 か所)
//
// AGENTS.md の規約「ログは機械的に正確な日本語の文で書く」を**コードで担う**
// ヘッダ。書き手 (loop / essay / webfetch) は事実 (主語・数値) を渡すだけで、
//   - 数に単位を添える (29 → 「29 ミリ秒」)
//   - 文の末尾に 「。」 を付ける
//   - log.tsv の 4 列の形 (時刻 \t 出元 \t 事象 \t 内容) を保つ
// をこの 1 か所が機械的にやる。鍵語だけの行や圧縮形 (=28ms) はここからは
// 出せない。整形器は増やさない — 文の形を変えるときはこの 1 ファイルだけ触る。
#ifndef KOTOBA_LOGFMT_HPP
#define KOTOBA_LOGFMT_HPP
#include <mutex>
#include <cstdio>
#include <ctime>
#include <string>

// ---- 数の整形 (単位は機械的に添える) ----
inline std::string jp_ms(long long v){ return std::to_string(v)+" ミリ秒"; }
inline std::string jp_ken(long v){ return std::to_string(v)+" 件"; }
inline std::string jp_mo(long v){ return std::to_string(v)+" 文字"; }
// 割合: 「11 文のうち 9 文」の形 (全体を先に、部分を後に。機械的に 1 か所)
inline std::string jp_uchiwake(long whole,long part,const char* unit){
    return std::to_string(whole)+" "+unit+"のうち "+std::to_string(part)+" "+unit;
}

// log_fact: log.tsv に 1 行 1 事実で書く。
//   topic    = 事象の主語 (名詞句。logscan が検査する鍵。文にはしない)
//   sentence = 完全な文 (末尾の「。」は機械的に付ける)
inline void log_fact(const std::string& src,const std::string& topic,
                     std::string sentence){
    static std::mutex log_mu;                   // 並列の語から同時に書かれる
    if(sentence.empty()) return;
    if(sentence.rfind("。")==std::string::npos) sentence+="。";
    std::lock_guard<std::mutex> lk(log_mu);
    FILE* f=fopen("log.tsv","ab");
    if(!f) return;
    std::fprintf(f,"%ld\t%s\t%s\t%s\n",(long)time(nullptr),
        src.c_str(),topic.c_str(),sentence.c_str());
    fclose(f);
}
#endif
