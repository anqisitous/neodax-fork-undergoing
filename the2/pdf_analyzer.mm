#include "pdf_analyzer.hpp"

#if defined(__APPLE__)

#import <PDFKit/PDFKit.h>

#include <utility>

namespace {

std::string utf8(NSString *value) {
    if (!value) return std::string();
    const char *s = [value UTF8String];
    return s ? std::string(s) : std::string();
}

std::string exception_message(NSException *exception) {
    return utf8([exception reason]);
}

} // namespace

namespace the2_pdf {

bool analyze(const char *path, Analysis &out, std::string &err) {
    out = Analysis();
    err.clear();
    if (!path || !*path) {
        err = "pdf path is empty";
        return false;
    }

    @autoreleasepool {
        @try {
            NSString *file = [NSString stringWithUTF8String:path];
            if (!file) {
                err = std::string("pdf path is not UTF-8: ") + path;
                return false;
            }
            NSURL *url = [NSURL fileURLWithPath:file];
            PDFDocument *document = [[PDFDocument alloc] initWithURL:url];
            if (!document) {
                err = std::string("cannot open pdf ") + path;
                return false;
            }
            if (document.isLocked && ![document unlockWithPassword:@""]) {
                err = std::string("pdf is locked ") + path;
                return false;
            }

            const NSUInteger count = document.pageCount;
            if (count == 0) {
                err = "pdf has no pages";
                return false;
            }

            NSDictionary *attributes = document.documentAttributes;
            id title = attributes ? [attributes objectForKey:PDFDocumentTitleAttribute] : nil;
            if ([title isKindOfClass:[NSString class]]) out.title = utf8(title);

            out.pages.reserve(count);
            for (NSUInteger i = 0; i < count; ++i) {
                PDFPage *page = [document pageAtIndex:i];
                if (!page) {
                    err = "cannot read pdf page " + std::to_string(i + 1);
                    out = Analysis();
                    return false;
                }
                PDFRect box = [page boundsForBox:kPDFDisplayBoxMediaBox];
                Page result;
                result.number = static_cast<std::size_t>(i + 1);
                result.width = box.size.width;
                result.height = box.size.height;
                result.characters = page.numberOfCharacters;
                result.text = utf8(page.string);
                out.pages.push_back(std::move(result));
            }
        } @catch (NSException *exception) {
            err = "pdf analysis failed: " + exception_message(exception);
            out = Analysis();
            return false;
        }
    }
    return true;
}

} // namespace the2_pdf

#endif /* __APPLE__ */
