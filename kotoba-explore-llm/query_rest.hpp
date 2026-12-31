#ifndef KOTOBA_QUERY_REST_HPP
#define KOTOBA_QUERY_REST_HPP

#include <cstdio>
#include <fstream>
#include <string>
#include <utility>
#include <vector>

struct QueryRest {
    std::string term;
    std::string url;
};

inline std::string query_rest_escape(const std::string& value) {
    std::string out;
    for (char c : value) {
        if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') continue;
        else if (c == '\t') out += "\\t";
        else out += c;
    }
    return out;
}

inline std::string query_rest_unescape(const std::string& value) {
    std::string out;
    for (std::size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\\' && i + 1 < value.size()) {
            const char next = value[++i];
            if (next == 'n') out += '\n';
            else if (next == 't') out += '\t';
            else out += next;
        } else out += value[i];
    }
    return out;
}

inline std::vector<QueryRest> query_rest_read(const char* path = "queries.rest") {
    std::vector<QueryRest> out;
    std::ifstream in(path);
    std::string line;
    QueryRest current;
    auto flush = [&] {
        if (!current.term.empty()) out.push_back(current);
        current = QueryRest{};
    };
    while (std::getline(in, line)) {
        if (line.rfind("SEARCH ", 0) == 0) {
            flush();
            current.term = query_rest_unescape(line.substr(7));
        } else if (line.rfind("GET ", 0) == 0) {
            current.url = query_rest_unescape(line.substr(4));
        } else if (line == "###") flush();
    }
    flush();
    return out;
}

inline bool query_rest_append(const QueryRest& entry, const char* path = "queries.rest") {
    if (entry.term.empty()) return false;
    for (const QueryRest& existing : query_rest_read(path))
        if (existing.term == entry.term && existing.url == entry.url) return false;
    std::FILE* out = std::fopen(path, "ab");
    if (!out) return false;
    std::fprintf(out, "SEARCH %s\n", query_rest_escape(entry.term).c_str());
    if (!entry.url.empty())
        std::fprintf(out, "GET %s\n", query_rest_escape(entry.url).c_str());
    std::fprintf(out, "###\n");
    std::fclose(out);
    return true;
}

inline void query_rest_write(const std::vector<QueryRest>& entries,
                             const char* path = "queries.rest") {
    std::FILE* out = std::fopen(path, "wb");
    if (!out) return;
    for (const QueryRest& entry : entries) {
        if (entry.term.empty()) continue;
        std::fprintf(out, "SEARCH %s\n", query_rest_escape(entry.term).c_str());
        if (!entry.url.empty())
            std::fprintf(out, "GET %s\n", query_rest_escape(entry.url).c_str());
        std::fprintf(out, "###\n");
    }
    std::fclose(out);
}

#endif
