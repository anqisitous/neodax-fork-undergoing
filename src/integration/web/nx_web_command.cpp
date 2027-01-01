#include "nx_web.hpp"
#include "nx_video.hpp"

#include <algorithm>
#include <cerrno>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <limits>
#include <set>
#include <sstream>

namespace nxweb {
namespace {

struct Arguments {
    std::map<std::string, std::string> values;
    std::set<std::string> flags;
    std::vector<std::string> positional;
};

bool is_flag_name(const std::string &name) {
    static const std::set<std::string> names = {
        "plan", "no-cancel", "no-browser", "refresh-cookies", "help"
    };
    return names.count(name) != 0;
}

Arguments parse_arguments(int argc, char **argv) {
    Arguments out;
    for (int i = 2; i < argc; ++i) {
        std::string arg = argv[i] ? argv[i] : "";
        if (arg.rfind("--", 0) == 0 && arg.size() > 2) {
            const std::string name = arg.substr(2);
            if (is_flag_name(name)) {
                out.flags.insert(name);
            } else if (i + 1 < argc) {
                out.values[name] = argv[++i];
            } else {
                out.values[name] = "";
            }
        } else {
            out.positional.push_back(arg);
        }
    }
    return out;
}

std::string value(const Arguments &args, const std::string &name,
                  const std::string &fallback = "") {
    auto it = args.values.find(name);
    return it == args.values.end() ? fallback : it->second;
}

bool has(const Arguments &args, const std::string &name) {
    return args.flags.count(name) != 0;
}

uint64_t number(const std::string &text, uint64_t fallback) {
    if (text.empty()) return fallback;
    char *end = nullptr;
    errno = 0;
    unsigned long long value = std::strtoull(text.c_str(), &end, 10);
    return errno == 0 && end && *end == '\0' ? static_cast<uint64_t>(value) : fallback;
}

double real_number(const std::string &text, double fallback) {
    if (text.empty()) return fallback;
    char *end = nullptr;
    double value = std::strtod(text.c_str(), &end);
    return end && end != text.c_str() && *end == '\0' ? value : fallback;
}

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool ends_with(const std::string &s, const std::string &suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool is_media_url(const std::string &url) {
    const std::string u = lower(url);
    size_t q = u.find_first_of("?#");
    const std::string path = q == std::string::npos ? u : u.substr(0, q);
    return ends_with(path, ".mp4") || ends_with(path, ".m4v") ||
           ends_with(path, ".webm") || ends_with(path, ".mov") ||
           ends_with(path, ".ts") || ends_with(path, ".m4s") ||
           ends_with(path, ".mp3") || ends_with(path, ".wav");
}

bool is_playlist_url(const std::string &url) {
    const std::string u = lower(url);
    size_t q = u.find_first_of("?#");
    const std::string path = q == std::string::npos ? u : u.substr(0, q);
    return ends_with(path, ".m3u8") || ends_with(path, ".mpd");
}

void print_usage(FILE *out, bool video_mode) {
    std::fprintf(out,
        "usage: %s --url URL [options]\n"
        "  --browser-path PATH  browser .app or Cookies DB (or browser_path.tsv)\n"
        "  --cookie-file PATH   hex cookie.tsv (default: cookie.tsv)\n"
        "  --host TEXT          browser cookie host filter\n"
        "  --offset N           current byte position (default: 0)\n"
        "  --sequence N         current HLS media sequence\n"
        "  --seconds N          current video.currentTime\n"
        "  --bytes N            bytes to read from current position (default: 16384)\n"
        "  --segments N         current and following segments (default: 1)\n"
        "  --playlist-file PATH read an HLS playlist from a local file\n"
        "  --max-requests N     planned request limit (default: 8)\n"
        "  --max-in-flight N    concurrent requests (default: 2)\n"
        "  --timeout SEC        request timeout (default: 10)\n"
        "  --out PATH           save the first successful response body\n"
        "  --plan               print the plan without running segment requests\n"
        "  --no-browser         do not inspect the page with WKWebView\n"
        "  --no-cancel          do not cancel lower-priority requests\n",
        video_mode ? "neodax-ui video" : "neodax-ui web-scrape");
}

void print_cookie_usage(FILE *out) {
    std::fprintf(out,
        "usage: neodax-ui browser-cookie --browser-path PATH [--host TEXT] [--out cookie.tsv]\n"
        "       read_cookie [APP_OR_COOKIES_DB] [HOST_FILTER]\n");
}

std::string read_text_file(const std::string &path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) return "";
    std::ostringstream body;
    body << input.rdbuf();
    return body.str();
}

bool write_body(const std::string &path, const std::string &body) {
    if (path.empty()) return true;
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) return false;
    output.write(body.data(), static_cast<std::streamsize>(body.size()));
    return static_cast<bool>(output);
}

Response fetch_with_limit(Request &request, const std::map<std::string, std::string> &cookies,
                          int timeout) {
    Response response = native_fetch(request, cookie_for_url(request.url, cookies), timeout);
    if (request.max_bytes && response.body.size() > request.max_bytes) {
        response.body.resize(request.max_bytes);
        response.truncated = true;
    }
    if (request.length && response.body.size() > request.length) {
        response.body.resize(static_cast<size_t>(request.length));
        response.truncated = true;
    }
    return response;
}

bool load_playlist(const std::string &url, const std::map<std::string, std::string> &cookies,
                   int timeout, nxvideo::Playlist &playlist, std::string &error) {
    Request request;
    request.id = "playlist";
    request.url = url;
    request.kind = RequestKind::Playlist;
    request.priority = 90;
    request.max_bytes = 256 * 1024;
    Response response = fetch_with_limit(request, cookies, timeout);
    if (response.status < 200 || response.status >= 400 || response.body.empty()) {
        error = response.error.empty() ? "playlist request failed" : response.error;
        return false;
    }
    playlist = nxvideo::parse_hls_playlist(response.effective_url.empty() ? url : response.effective_url,
                                           response.body);
    if (playlist.segments.empty()) {
        error = "no segments found (HLS or MPD SegmentURL playlist required)";
        return false;
    }
    return true;
}

void print_plan(const std::vector<Request> &requests, FILE *out) {
    for (const Request &request : requests) {
        std::fprintf(out, "PLAN\t%s\tpriority=%d\tsequence=%llu\toffset=%llu\tlength=%llu\turl=%s\n",
                     RequestScheduler::kind_name(request.kind), request.priority,
                     (unsigned long long)request.sequence,
                     (unsigned long long)request.offset,
                     (unsigned long long)request.length, request.url.c_str());
    }
}

int run_requests(std::vector<Request> requests, const Arguments &args,
                 const std::map<std::string, std::string> &cookies,
                 FILE *out, bool video_mode) {
    const size_t max_requests = static_cast<size_t>(number(value(args, "max-requests", "8"), 8));
    if (requests.size() > max_requests) requests.resize(std::max<size_t>(1, max_requests));
    print_plan(requests, out);
    if (has(args, "plan")) return 0;
    if (requests.empty()) {
        std::fprintf(out, "ERROR\tno requests\n");
        return 1;
    }

    ScheduleOptions options;
    options.max_in_flight = static_cast<size_t>(number(value(args, "max-in-flight", "2"), 2));
    options.cancel_lower_priority = !has(args, "no-cancel");
    RequestScheduler scheduler(std::move(requests), options);
    const int timeout = static_cast<int>(number(value(args, "timeout", "10"), 10));
    const int rc = scheduler.run([&](Request &request) {
        return fetch_with_limit(request, cookies, timeout);
    }, out);

    const std::string output = value(args, "out");
    if (!output.empty()) {
        bool first = true;
        for (const Request &request : scheduler.requests()) {
            if (request.state != RequestState::Succeeded) continue;
            const std::string path = first ? output : output + "." + request.id;
            if (!write_body(path, request.response.body)) {
                std::fprintf(out, "ERROR\tcannot write %s\n", path.c_str());
                return 1;
            }
            std::fprintf(out, "WROTE\t%s\t%s\tbytes=%zu\n", request.id.c_str(), path.c_str(),
                         request.response.body.size());
            first = false;
        }
    }
    (void)video_mode;
    return rc;
}

std::vector<Request> inspection_candidates(const Inspection &inspection) {
    std::vector<Request> result = requests_from_json(inspection.json, inspection.url);
    if (result.empty() && !inspection.html.empty())
        result = requests_from_html(inspection.html, inspection.url);
    return result;
}

} // namespace

int browser_cookie_command(int argc, char **argv, FILE *out) {
    const Arguments args = parse_arguments(argc, argv);
    if (has(args, "help")) { print_cookie_usage(out); return 0; }
    std::string path = value(args, "browser-path", value(args, "path"));
    if (path.empty() && !args.positional.empty()) path = args.positional.front();
    if (path.empty()) path = browser_path_from_file();
    const std::string output = value(args, "out", "cookie.tsv");
    const std::string host = value(args, "host",
        args.positional.size() > 1 ? args.positional[1] : "");
    std::string error;
    const std::string added = read_browser_cookies(path, host, output, error);
    if (added.empty()) {
        std::fprintf(out, "ERROR\t%s\n", error.c_str());
        return 1;
    }
    std::fprintf(out, "COOKIES\tadded=%s\tpath=%s\n", added.c_str(), output.c_str());
    return 0;
}

int web_scrape_command(int argc, char **argv, FILE *out, bool video_mode) {
    const Arguments args = parse_arguments(argc, argv);
    if (has(args, "help")) { print_usage(out, video_mode); return 0; }
    std::string url = value(args, "url");
    if (url.empty() && !args.positional.empty()) url = args.positional.front();
    if (url.empty()) {
        print_usage(out, video_mode);
        return 2;
    }
    if (!native_available()) {
        std::fprintf(out, "ERROR\tnative browser/network adapter is unavailable\n");
        return 1;
    }

    const std::string cookie_path = value(args, "cookie-file", "cookie.tsv");
    std::map<std::string, std::string> cookies = load_cookie_tsv(cookie_path);
    std::string browser_path = value(args, "browser-path");
    if (browser_path.empty()) browser_path = browser_path_from_file();
    if ((!browser_path.empty() && cookies.empty()) || has(args, "refresh-cookies")) {
        std::string error;
        const std::string added = read_browser_cookies(browser_path, value(args, "host"),
                                                       cookie_path, error);
        if (!added.empty()) cookies = load_cookie_tsv(cookie_path);
        else if (has(args, "refresh-cookies")) {
            std::fprintf(out, "ERROR\t%s\n", error.c_str());
            return 1;
        }
    }

    const int timeout = static_cast<int>(number(value(args, "timeout", "10"), 10));
    const uint64_t offset = number(value(args, "offset", "0"), 0);
    const uint64_t sequence = number(value(args, "sequence",
        std::to_string(std::numeric_limits<uint64_t>::max())), std::numeric_limits<uint64_t>::max());
    const double seconds = real_number(value(args, "seconds", "-1"), -1.0);
    const size_t bytes = static_cast<size_t>(std::min<uint64_t>(number(value(args, "bytes", "16384"), 16384),
                                                                 1024 * 1024));
    const size_t segment_count = static_cast<size_t>(std::min<uint64_t>(number(value(args, "segments", "1"), 1), 8));

    std::vector<Request> requests;
    if (video_mode) {
        nxvideo::Playlist playlist;
        const nxvideo::Playlist *playlist_ptr = nullptr;
        std::string media_url = url;
        const std::string playlist_file = value(args, "playlist-file");

        if (!playlist_file.empty()) {
            const std::string body = read_text_file(playlist_file);
            if (body.empty()) {
                std::fprintf(out, "ERROR\tcannot read playlist %s\n", playlist_file.c_str());
                return 1;
            }
            playlist = nxvideo::parse_hls_playlist(url, body);
            if (playlist.segments.empty()) {
                std::fprintf(out, "ERROR\tno segments found in %s\n", playlist_file.c_str());
                return 1;
            }
            playlist_ptr = &playlist;
        } else if (is_playlist_url(url)) {
            std::string error;
            if (!load_playlist(url, cookies, timeout, playlist, error)) {
                std::fprintf(out, "ERROR\t%s\n", error.c_str());
                return 1;
            }
            playlist_ptr = &playlist;
        } else if (!is_media_url(url) && !has(args, "no-browser")) {
            std::string error;
            Inspection inspection = inspect_browser(url, cookie_for_url(url, cookies), timeout, error);
            std::vector<Request> candidates = inspection_candidates(inspection);
            for (const Request &candidate : candidates) {
                if (candidate.kind == RequestKind::Playlist || candidate.kind == RequestKind::Segment) {
                    media_url = candidate.url;
                    if (candidate.kind == RequestKind::Playlist) {
                        std::string playlist_error;
                        if (!load_playlist(candidate.url, cookies, timeout, playlist, playlist_error)) {
                            std::fprintf(out, "ERROR\t%s\n", playlist_error.c_str());
                            return 1;
                        }
                        playlist_ptr = &playlist;
                    }
                    break;
                }
            }
            // 現在位置の依頼を先に作り、検査で見つかった他の通信は後ろに置く。
            std::vector<Request> current;
            if (playlist_ptr) {
                current = nxvideo::plan_requests(media_url, playlist_ptr, offset, sequence,
                                                 seconds, bytes, segment_count);
            } else if (!media_url.empty() && media_url != url) {
                current.push_back(nxvideo::direct_range_request(media_url, offset, bytes, seconds));
            } else {
                current.push_back(nxvideo::direct_range_request(url, offset, bytes, seconds));
            }
            size_t sequence_number = current.size();
            for (Request candidate : candidates) {
                if (candidate.url == media_url) continue;
                candidate.sequence = sequence_number++;
                candidate.priority = std::min(candidate.priority, 40);
                current.push_back(std::move(candidate));
            }
            requests = std::move(current);
        } else {
            requests.push_back(nxvideo::direct_range_request(url, offset, bytes, seconds));
        }

        if (requests.empty() && playlist_ptr) {
            requests = nxvideo::plan_requests(url, playlist_ptr, offset, sequence, seconds,
                                               bytes, segment_count);
        }
    } else {
        std::vector<Request> candidates;
        if (!has(args, "no-browser")) {
            std::string error;
            Inspection inspection = inspect_browser(url, cookie_for_url(url, cookies), timeout, error);
            candidates = inspection_candidates(inspection);
        }
        // 複数の media candidate があっても、現在位置に近い1本だけを
        // 採用する。script/resource は計画に残す。
        size_t selected_media = candidates.size();
        for (size_t i = 0; i < candidates.size(); ++i)
            if (candidates[i].kind == RequestKind::Segment) { selected_media = i; break; }
        if (selected_media == candidates.size())
            for (size_t i = 0; i < candidates.size(); ++i)
                if (candidates[i].kind == RequestKind::Playlist) { selected_media = i; break; }
        if (selected_media < candidates.size()) {
            std::vector<Request> filtered;
            for (size_t i = 0; i < candidates.size(); ++i) {
                const bool media = candidates[i].kind == RequestKind::Segment ||
                                   candidates[i].kind == RequestKind::Playlist;
                if (media && i != selected_media) continue;
                filtered.push_back(std::move(candidates[i]));
            }
            candidates = std::move(filtered);
        }
        if (candidates.empty()) {
            Request page;
            page.id = "page";
            page.url = url;
            page.kind = RequestKind::Page;
            page.priority = 80;
            page.max_bytes = 256 * 1024;
            candidates.push_back(std::move(page));
        }
        requests = std::move(candidates);
    }

    return run_requests(std::move(requests), args, cookies, out, video_mode);
}

} // namespace nxweb

extern "C" int nx_web_scrape_command(int argc, char **argv, FILE *out) {
    return nxweb::web_scrape_command(argc, argv, out, false);
}
extern "C" int nx_video_scrape_command(int argc, char **argv, FILE *out) {
    return nxweb::web_scrape_command(argc, argv, out, true);
}
extern "C" int nx_browser_cookie_command(int argc, char **argv, FILE *out) {
    return nxweb::browser_cookie_command(argc, argv, out);
}
