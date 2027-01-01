// read_cookie.cpp — browser_path.tsv / app path から cookie.tsv を作る。
// Python の read_cookie.py を native neodax コマンドの薄い入口に置き換える。
#include "integration/web/nx_web.hpp"

#include <cstdio>
#include <vector>

int main(int argc, char **argv) {
    std::vector<char *> args;
    args.push_back(argv[0]);
    args.push_back(const_cast<char *>("browser-cookie"));
    for (int i = 1; i < argc; ++i) args.push_back(argv[i]);
    args.push_back(nullptr);
    return nx_browser_cookie_command(static_cast<int>(args.size()) - 1, args.data(), stdout);
}
