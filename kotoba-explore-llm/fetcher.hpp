#ifndef KOTOBA_FETCHER_HPP
#define KOTOBA_FETCHER_HPP

#include <cstddef>
#include <string>

// browser.mm / nx_web の native adapter を使う fetcher.py の C++ 版。
std::string fetch(const std::string &url, int timeout_seconds = 30);
std::string fetch_text(const std::string &url, int timeout_seconds = 30,
                       size_t limit = 200000);

#endif
