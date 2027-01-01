#ifndef THE2_PDF_ANALYZER_HPP
#define THE2_PDF_ANALYZER_HPP

#include <cstddef>
#include <string>
#include <vector>

namespace the2_pdf {

struct Page {
    std::size_t number = 0; /* 1始まり */
    double width = 0, height = 0;
    std::size_t characters = 0;
    std::string text;
};

struct Analysis {
    std::string title;
    std::vector<Page> pages;
};

/* PDFの本文・ページ寸法・タイトルを読み取る。 */
bool analyze(const char *path, Analysis &out, std::string &err);

} // namespace the2_pdf

#endif
