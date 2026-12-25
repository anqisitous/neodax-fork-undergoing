// hexio.hpp — 構造化データの葉を hex で足す/戻す (共通部品)。
//
// なぜ hex か: TAB・改行・空白を含む語や URL をそのまま列に置くと行が
// 壊れる。hex ならどんなバイト列でも括弧構造の葉に収まる。
//
// hex_maybe: 旧形式 (hex でない列) も読める。データは版で残す — 書く側が
// 新形式に替わっても、古い行は decode できないなら生のまま使う。
#ifndef KOTOBA_HEXIO_HPP
#define KOTOBA_HEXIO_HPP

#include <string>
#include <vector>
#include <cctype>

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

// context.hex の形: (term (url (title) (body)) (reason))
// 葉はすべて hex。括弧は語→出典→タイトル/本文の依存階層だけを表す。
struct ContextHexNode {
    std::string value;
    std::vector<ContextHexNode> children;
};
inline bool context_hex_node(const std::string& s,size_t& p,ContextHexNode& n){
    while(p<s.size()&&std::isspace((unsigned char)s[p])) p++;
    if(p>=s.size()||s[p++]!='(') return false;
    while(p<s.size()){
        while(p<s.size()&&std::isspace((unsigned char)s[p])) p++;
        if(p>=s.size()) return false;
        if(s[p]==')'){ p++; return true; }
        if(s[p]=='('){ ContextHexNode child; if(!context_hex_node(s,p,child)) return false; n.children.push_back(child); }
        else {
            size_t b=p;
            while(p<s.size()&&!std::isspace((unsigned char)s[p])&&s[p]!='('&&s[p]!=')') p++;
            if(b==p) return false;
            ContextHexNode child; child.value=s.substr(b,p-b); n.children.push_back(child);
        }
    }
    return false;
}
inline bool context_hex_read(const std::string& line,std::string& term,
                             std::string& url,std::string& title,
                             std::string& body,std::string& reason){
    size_t p=0; ContextHexNode root;
    if(!context_hex_node(line,p,root)) return false;
    while(p<line.size()&&std::isspace((unsigned char)line[p])) p++;
    if(p!=line.size()||root.children.size()!=3) return false;
    const auto& src=root.children[1];
    if(!root.children[0].children.empty()||src.children.size()!=3
       ||src.children[0].children.size()!=0||src.children[1].children.size()>1
       ||src.children[2].children.size()!=1||root.children[2].children.size()!=1) return false;
    term=hex_decode(root.children[0].value);
    url=hex_decode(src.children[0].value);
    title=src.children[1].children.empty()?std::string():hex_decode(src.children[1].children[0].value);
    body=hex_decode(src.children[2].children[0].value);
    reason=hex_decode(root.children[2].children[0].value);
    return true;
}
#endif
