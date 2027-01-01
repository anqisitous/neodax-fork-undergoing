#include "pdf_analyzer.hpp"

namespace the2_pdf {

bool analyze(const char *path, Analysis &out, std::string &err) {
    (void)path;
    (void)out;
    err = "pdf は macOS でだけ読める";
    return false;
}

} // namespace the2_pdf
