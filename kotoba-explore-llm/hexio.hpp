// hexio.hpp — TSV の 1 列を hex で足す/戻す (共通部品。ここ 1 か所だけ)。
//
// なぜ hex か: TAB・改行・空白を含む語や URL をそのまま列に置くと行が
// 壊れる。hex ならどんなバイト列でも 1 列に収まる。行の構造 (列数) は
// 変わらないので、読む側は列の位置で意味を受け取る。
//
// hex_maybe: 旧形式 (hex でない列) も読める。データは版で残す — 書く側が
// 新形式に替わっても、古い行は decode できないなら生のまま使う。
#ifndef KOTOBA_HEXIO_HPP
#define KOTOBA_HEXIO_HPP

#include <string>

inline std::string hex_encode(const std::string& s){
    static const char* d="0123456789ABCDEF";
    std::string o;
    for(unsigned char c:s){ o+=d[c>>4]; o+=d[c&15]; }
    return o;
}
inline std::string hex_decode(const std::string& s){
    auto v=[](char c)->int{
        if(c>='0'&&c<='9') return c-'0';
        if(c>='A'&&c<='F') return c-'A'+10;
        if(c>='a'&&c<='f') return c-'a'+10;
        return -1; };
    std::string o;
    for(size_t i=0;i+1<s.size();i+=2){
        int h=v(s[i]),l=v(s[i+1]);
        if(h<0||l<0) return "";
        o+=(char)((h<<4)|l);
    }
    return o;
}
// 列が hex なら戻し、違えば (旧形式の行なら) 生のまま返す。
inline std::string hex_maybe(const std::string& s){
    if(s.empty()) return s;
    for(char c:s)
        if(!((c>='0'&&c<='9')||(c>='A'&&c<='F')||(c>='a'&&c<='f')))
            return s;   // hex 以外の文字がある = 旧形式
    std::string d=hex_decode(s);
    return d.empty() ? s : d;
}
#endif
