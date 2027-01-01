#include "nx_web.hpp"

#include "../nx_json.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <future>
#include <set>
#include <sstream>
#include <thread>

namespace nxweb {
namespace {

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(std::string s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

bool starts_with(const std::string &s, const std::string &prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

std::string path_only(const std::string &url) {
    size_t p = url.find("://");
    if (p == std::string::npos) {
        size_t z = url.find_first_of("?#");
        return url.substr(0, z);
    }
    size_t b = p + 3;
    size_t e = url.find_first_of("/?#", b);
    if (e == std::string::npos) return "";
    if (url[e] != '/') return "/";
    size_t z = url.find_first_of("?#", e);
    return url.substr(e, z == std::string::npos ? std::string::npos : z - e);
}

bool ends_with(const std::string &s, const std::string &suffix) {
    return s.size() >= suffix.size() &&
           s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

std::string normalize_path(const std::string &path) {
    const bool absolute = !path.empty() && path[0] == '/';
    const bool trailing_slash = path.size() > 1 && path.back() == '/';
    std::vector<std::string> parts;
    size_t p = 0;
    while (p <= path.size()) {
        size_t e = path.find('/', p);
        if (e == std::string::npos) e = path.size();
        std::string part = path.substr(p, e - p);
        if (part.empty() || part == ".") {
            // repeated slash and . are not significant
        } else if (part == "..") {
            if (!parts.empty()) parts.pop_back();
        } else {
            parts.push_back(part);
        }
        if (e == path.size()) break;
        p = e + 1;
    }
    std::string out = absolute ? "/" : "";
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += '/';
        out += parts[i];
    }
    if (out.empty() && absolute) out = "/";
    if (trailing_slash && out.size() > 1 && out.back() != '/') out += '/';
    return out;
}

RequestKind kind_from_url(const std::string &url, const std::string &initiator = "") {
    const std::string p = lower(path_only(url));
    const std::string i = lower(initiator);
    const std::string host = lower(host_of(url));
    const bool youtube = host == "youtube.com" || ends_with(host, ".youtube.com");
    const bool google_video = host == "googlevideo.com" || ends_with(host, ".googlevideo.com");
    if (ends_with(p, ".m3u8") || ends_with(p, ".mpd")) return RequestKind::Playlist;
    // YouTubeの実際のメディア応答は拡張子を持たない /videoplayback です。
    // watchページやplayer APIのJSONを動画と誤認しないよう、ホストとpathを分けます。
    if ((google_video && p.find("videoplayback") != std::string::npos) ||
        (youtube && (p.find("videoplayback") != std::string::npos ||
                     p.find("get_video") != std::string::npos)))
        return RequestKind::Segment;
    if (youtube && (p.find("youtubei/v1/player") != std::string::npos ||
                    p.find("api/player") != std::string::npos))
        return RequestKind::Resource;
    if (ends_with(p, ".mp4") || ends_with(p, ".m4v") || ends_with(p, ".webm") ||
        ends_with(p, ".mov") || ends_with(p, ".ts") || ends_with(p, ".m4s") ||
        ends_with(p, ".mp3") || ends_with(p, ".wav") || i.find("video") != std::string::npos ||
        i.find("media") != std::string::npos)
        return RequestKind::Segment;
    if (ends_with(p, ".js") || ends_with(p, ".mjs")) return RequestKind::Script;
    if (ends_with(p, ".json") || ends_with(p, ".xml") || ends_with(p, ".txt")) return RequestKind::Resource;
    return RequestKind::Other;
}

size_t default_limit(RequestKind kind) {
    switch (kind) {
        case RequestKind::Segment: return 16 * 1024;
        case RequestKind::Playlist: return 256 * 1024;
        case RequestKind::Script: return 256 * 1024;
        case RequestKind::Resource: return 64 * 1024;
        default: return 64 * 1024;
    }
}

int default_priority(RequestKind kind) {
    switch (kind) {
        case RequestKind::Segment: return 100;
        case RequestKind::Playlist: return 90;
        case RequestKind::Resource: return 20;
        case RequestKind::Script: return 10;
        case RequestKind::Page: return 80;
        default: return 0;
    }
}

bool ignored_url(const std::string &url) {
    const std::string u = lower(url);
    return u.empty() || starts_with(u, "blob:") || starts_with(u, "data:") ||
           starts_with(u, "javascript:") || starts_with(u, "about:");
}

void append_candidate(std::vector<Request> &out, std::set<std::string> &seen,
                      const std::string &raw_url, const std::string &base_url,
                      const std::string &initiator, RequestKind forced,
                      double position_seconds, size_t &sequence) {
    if (ignored_url(raw_url)) return;
    const std::string url = resolve_url(base_url, trim(raw_url));
    if (ignored_url(url) || !seen.insert(url).second) return;
    RequestKind kind = forced == RequestKind::Other ? kind_from_url(url, initiator) : forced;
    if (kind == RequestKind::Other && forced == RequestKind::Other) {
        // Images, CSS and analytics are not useful scraping candidates.
        return;
    }
    Request r;
    r.id = "candidate-" + std::to_string(sequence);
    r.url = url;
    r.kind = kind;
    r.priority = default_priority(kind);
    r.sequence = sequence++;
    r.max_bytes = default_limit(kind);
    r.position_seconds = position_seconds;
    if (kind == RequestKind::Segment) {
        r.offset = 0;
        r.length = r.max_bytes;
    }
    out.push_back(std::move(r));
}

const nx_json_t *json_string_value(const nx_json_t *v) {
    return v && nx_json_is(v, NX_JSON_STR) ? v : nullptr;
}

} // namespace

RequestScheduler::RequestScheduler(std::vector<Request> requests, ScheduleOptions options)
    : requests_(std::move(requests)), options_(options) {
    options_.max_in_flight = std::max<size_t>(1, options_.max_in_flight);
    std::stable_sort(requests_.begin(), requests_.end(), [](const Request &a, const Request &b) {
        if (a.priority != b.priority) return a.priority > b.priority;
        return a.sequence < b.sequence;
    });
}

const char *RequestScheduler::kind_name(RequestKind kind) {
    switch (kind) {
        case RequestKind::Page: return "page";
        case RequestKind::Playlist: return "playlist";
        case RequestKind::Segment: return "segment";
        case RequestKind::Script: return "script";
        case RequestKind::Resource: return "resource";
        default: return "other";
    }
}

const char *RequestScheduler::state_name(RequestState state) {
    switch (state) {
        case RequestState::Pending: return "pending";
        case RequestState::Running: return "running";
        case RequestState::Succeeded: return "succeeded";
        case RequestState::Failed: return "failed";
        case RequestState::Cancelled: return "cancelled";
    }
    return "unknown";
}

size_t RequestScheduler::cancel_pending(const std::string &keep_id) {
    size_t n = 0;
    for (Request &r : requests_) {
        if (r.state == RequestState::Pending && r.id != keep_id) {
            r.state = RequestState::Cancelled;
            r.cancellation_order = ++cancel_counter_;
            r.cancelled->store(true);
            ++n;
        }
    }
    return n;
}

size_t RequestScheduler::cancel_running(const std::string &keep_id) {
    size_t n = 0;
    std::vector<Request *> targets;
    for (Request &r : requests_)
        if (r.state == RequestState::Running && r.id != keep_id) targets.push_back(&r);
    std::stable_sort(targets.begin(), targets.end(), [](const Request *a, const Request *b) {
        // early = 開始が早い = 今も長く実行している。優先度ではなく oldest first。
        if (a->started_at != b->started_at) return a->started_at < b->started_at;
        return a->sequence < b->sequence;
    });
    for (Request *r : targets) {
        r->cancellation_order = ++cancel_counter_;
        r->cancelled->store(true);
        ++n;
    }
    return n;
}

size_t RequestScheduler::cancel_lower_priority(const std::string &keep_id) {
    const Request *keep = nullptr;
    for (const Request &r : requests_) if (r.id == keep_id) { keep = &r; break; }
    if (!keep) return 0;
    size_t n = 0;

    // 未実行分は、現在の依頼より低い優先度から効率よく消せる。
    for (Request &r : requests_) {
        if (r.id == keep_id || r.priority >= keep->priority) continue;
        if (r.state == RequestState::Pending) {
            r.state = RequestState::Cancelled;
            r.cancellation_order = ++cancel_counter_;
            r.cancelled->store(true);
            ++n;
        }
    }

    // 実行済み分は別軸。priority ではなく、ずっと前から走っているもの
    // （started_at が古いもの）から取消フラグを立てる。
    std::vector<Request *> running;
    for (Request &r : requests_)
        if (r.id != keep_id && r.state == RequestState::Running) running.push_back(&r);
    std::stable_sort(running.begin(), running.end(), [](const Request *a, const Request *b) {
        if (a->started_at != b->started_at) return a->started_at < b->started_at;
        return a->sequence < b->sequence;
    });
    for (Request *r : running) {
        r->cancellation_order = ++cancel_counter_;
        r->cancelled->store(true);
        ++n;
    }
    return n;
}

int RequestScheduler::run(const std::function<Response(Request &)> &fetch, FILE *log) {
    if (!fetch) return 1;
    bool any_success = false;
    bool any_segment_success = false;
    bool has_segment_request = false;
    std::set<std::string> initially_cancelled;
    for (const Request &r : requests_) {
        if (r.kind == RequestKind::Segment && r.priority >= 100) has_segment_request = true;
        if (r.state == RequestState::Cancelled) initially_cancelled.insert(r.id);
    }

    auto run_pass = [&](bool enforce_priority, size_t concurrency) -> bool {
        struct Active {
            size_t index;
            std::future<Response> future;
        };
        std::vector<Active> active;
        bool launched_any = true;
        while (launched_any || !active.empty()) {
            launched_any = false;
            // まず完了した通信を回収する。
            for (size_t i = 0; i < active.size();) {
                if (active[i].future.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
                    ++i;
                    continue;
                }
                Request &r = requests_[active[i].index];
                try { r.response = active[i].future.get(); }
                catch (const std::exception &e) {
                    r.response = Response();
                    r.response.error = e.what();
                }
                if (r.cancelled->load() || r.state == RequestState::Cancelled) {
                    r.state = RequestState::Cancelled;
                } else {
                    const int s = r.response.status;
                    const bool ok = (s >= 200 && s < 400) || (s == 0 && !r.response.body.empty());
                    r.state = ok ? RequestState::Succeeded : RequestState::Failed;
                }
                if (log) {
                    std::fprintf(log, "RESPONSE\t%s\t%s\tstatus=%d\tbytes=%zu\ttruncated=%s\n",
                                 r.id.c_str(), state_name(r.state), r.response.status,
                                 r.response.body.size(), r.response.truncated ? "yes" : "no");
                    std::fflush(log);
                }
                if (r.state == RequestState::Succeeded) {
                    any_success = true;
                    if (r.kind == RequestKind::Segment) any_segment_success = true;
                }
                active.erase(active.begin() + static_cast<std::ptrdiff_t>(i));
                launched_any = true;
            }

            // 優先度順に先着させる。Segment を起こしたら、低優先度の
            // Pending を先に消し、Running には取消フラグを立てる。
            while (active.size() < concurrency) {
                size_t pick = requests_.size();
                for (size_t i = 0; i < requests_.size(); ++i) {
                    if (requests_[i].state == RequestState::Pending) { pick = i; break; }
                }
                if (pick == requests_.size()) break;
                Request &r = requests_[pick];
                r.state = RequestState::Running;
                r.started_at = std::chrono::steady_clock::now();
                r.cancelled->store(false);
                if (enforce_priority && options_.cancel_lower_priority &&
                    r.kind == RequestKind::Segment && r.priority >= 100) {
                    const size_t cancelled = cancel_lower_priority(r.id);
                    if (log && cancelled) {
                        std::fprintf(log, "CANCEL\tkeep=%s\tcount=%zu\n", r.id.c_str(), cancelled);
                        std::fflush(log);
                    }
                }
                const size_t index = pick;
                active.push_back({index, std::async(std::launch::async, [&fetch, this, index]() {
                    return fetch(requests_[index]);
                })});
                launched_any = true;
            }
            if (!active.empty()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return any_success;
    };

    run_pass(true, options_.max_in_flight);
    // 現在のセグメントが取れなかったときは、取消した候補を順番に
    // 戻して fallback する。まとめて失敗を黙って捨てない。
    if (has_segment_request && !any_segment_success && options_.cancel_lower_priority) {
        for (Request &r : requests_) {
            if (r.state == RequestState::Cancelled && !initially_cancelled.count(r.id)) {
                r.state = RequestState::Pending;
                r.cancelled->store(false);
            }
        }
        run_pass(false, 1);
    }
    return any_success ? 0 : 1;
}

std::string host_of(const std::string &url) {
    size_t p = url.find("://");
    size_t b = p == std::string::npos ? 0 : p + 3;
    size_t e = url.find_first_of("/?#", b);
    std::string authority = url.substr(b, e == std::string::npos ? std::string::npos : e - b);
    size_t at = authority.rfind('@');
    if (at != std::string::npos) authority = authority.substr(at + 1);
    if (!authority.empty() && authority[0] == '[') {
        size_t close = authority.find(']');
        if (close != std::string::npos) authority = authority.substr(0, close + 1);
    } else {
        size_t colon = authority.rfind(':');
        if (colon != std::string::npos) authority = authority.substr(0, colon);
    }
    return lower(authority);
}

std::string resolve_url(const std::string &base, const std::string &relative) {
    std::string r = trim(relative);
    if (r.empty()) return "";
    if (starts_with(lower(r), "http://") || starts_with(lower(r), "https://")) return r;
    if (starts_with(r, "//")) {
        size_t p = base.find("://");
        return (p == std::string::npos ? "https:" : base.substr(0, p + 1)) + r;
    }
    size_t scheme = base.find("://");
    if (scheme == std::string::npos) return r;
    size_t authority_end = base.find('/', scheme + 3);
    if (authority_end == std::string::npos) authority_end = base.find_first_of("?#", scheme + 3);
    if (authority_end == std::string::npos) authority_end = base.size();
    const std::string root = base.substr(0, authority_end);
    if (r[0] == '/') {
        size_t z = r.find_first_of("?#");
        return root + normalize_path(r.substr(0, z)) + (z == std::string::npos ? "" : r.substr(z));
    }
    if (r[0] == '?') {
        size_t z = base.find_first_of("?#", scheme + 3);
        return (z == std::string::npos ? base : base.substr(0, z)) + r;
    }
    if (r[0] == '#') return base;
    std::string path = base.substr(authority_end);
    size_t q = path.find_first_of("?#");
    if (q != std::string::npos) path.resize(q);
    size_t slash = path.rfind('/');
    std::string dir = slash == std::string::npos ? "/" : path.substr(0, slash + 1);
    size_t z = r.find_first_of("?#");
    return root + normalize_path(dir + r.substr(0, z)) + (z == std::string::npos ? "" : r.substr(z));
}

std::string hex_encode(const std::string &s) {
    static const char *digits = "0123456789abcdef";
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) { out += digits[c >> 4]; out += digits[c & 15]; }
    return out;
}

std::string hex_decode(const std::string &s) {
    auto value = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    for (size_t i = 0; i + 1 < s.size(); i += 2) {
        int a = value(s[i]), b = value(s[i + 1]);
        if (a < 0 || b < 0) return "";
        out += static_cast<char>((a << 4) | b);
    }
    return out;
}

std::string hex_maybe(const std::string &s) {
    if (s.empty() || s.size() % 2) return s;
    for (char c : s) if (!std::isxdigit(static_cast<unsigned char>(c))) return s;
    std::string decoded = hex_decode(s);
    for (unsigned char c : decoded) if (c < 0x20 && c != '\t' && c != '\r' && c != '\n') return s;
    return decoded;
}

std::map<std::string, std::string> load_cookie_tsv(const std::string &path) {
    std::map<std::string, std::string> out;
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return out;
    char line[65536];
    while (std::fgets(line, sizeof line, f)) {
        std::string s(line);
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        size_t tab = s.find('\t');
        if (tab == std::string::npos) continue;
        out[hex_maybe(s.substr(0, tab))] = hex_maybe(s.substr(tab + 1));
    }
    std::fclose(f);
    return out;
}

std::string cookie_for_url(const std::string &url,
                           const std::map<std::string, std::string> &cookies) {
    const std::string host = host_of(url);
    auto exact = cookies.find(host);
    if (exact != cookies.end()) return exact->second;
    for (const auto &entry : cookies) {
        const std::string &domain = entry.first;
        if (host.size() > domain.size() &&
            host.compare(host.size() - domain.size(), domain.size(), domain) == 0 &&
            host[host.size() - domain.size() - 1] == '.') return entry.second;
    }
    return "";
}

std::string browser_path_from_file(const std::string &path) {
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return "";
    std::string result, line;
    char buf[4096];
    while (std::fgets(buf, sizeof buf, f)) {
        line = trim(buf);
        if (!line.empty() && line[0] != '#') result = line;
    }
    std::fclose(f);
    return result;
}

Request make_range_request(const std::string &id, const std::string &url,
                           RequestKind kind, int priority, uint64_t offset,
                           uint64_t length, size_t max_bytes,
                           double position_seconds) {
    Request r;
    r.id = id;
    r.url = url;
    r.kind = kind;
    r.priority = priority;
    r.sequence = 0;
    r.offset = offset;
    r.length = length;
    r.max_bytes = max_bytes ? max_bytes : (length ? static_cast<size_t>(length) : 256 * 1024);
    if (length && r.max_bytes > length) r.max_bytes = static_cast<size_t>(length);
    r.position_seconds = position_seconds;
    return r;
}

bool looks_like_playlist(const std::string &url, const std::string &body,
                         const std::string &content_type) {
    const std::string p = lower(path_only(url));
    if (ends_with(p, ".m3u8") || ends_with(p, ".mpd")) return true;
    const std::string ct = lower(content_type);
    if (ct.find("mpegurl") != std::string::npos || ct.find("dash+xml") != std::string::npos)
        return true;
    const std::string beginning = body.substr(0, std::min<size_t>(body.size(), 256));
    return beginning.find("#EXTM3U") != std::string::npos || beginning.find("<MPD") != std::string::npos;
}

std::vector<Request> requests_from_json(const std::string &json,
                                        const std::string &base_url) {
    std::vector<Request> out;
    nx_json_t *root = nx_json_parse(json.data(), json.size());
    if (!root) return out;
    std::set<std::string> seen;
    size_t sequence = 0;
    auto add = [&](const std::string &url, const std::string &initiator,
                   RequestKind forced, double position) {
        append_candidate(out, seen, url, base_url, initiator, forced, position, sequence);
    };
    const nx_json_t *videos = nx_json_get(root, "videos");
    if (videos && nx_json_is(videos, NX_JSON_ARR)) {
        for (size_t i = 0; i < videos->n; ++i) {
            const nx_json_t *v = nx_json_at(videos, i);
            if (const nx_json_t *s = json_string_value(v)) {
                add(nx_json_str(s), "video", RequestKind::Other, -1.0);
            } else if (v) {
                const nx_json_t *s = nx_json_get(v, "src");
                if (s && nx_json_is(s, NX_JSON_STR)) {
                    double pos = nx_json_number(nx_json_get(v, "currentTime"), -1.0);
                    add(nx_json_str(s), "video", RequestKind::Other, pos);
                }
            }
        }
    }
    const nx_json_t *resources = nx_json_get(root, "resources");
    if (resources && nx_json_is(resources, NX_JSON_ARR)) {
        for (size_t i = 0; i < resources->n; ++i) {
            const nx_json_t *v = nx_json_at(resources, i);
            if (!v) continue;
            const nx_json_t *u = nx_json_get(v, "url");
            if (!u || !nx_json_is(u, NX_JSON_STR)) continue;
            const nx_json_t *in = nx_json_get(v, "initiator");
            add(nx_json_str(u), in && nx_json_is(in, NX_JSON_STR) ? nx_json_str(in) : "",
                RequestKind::Other, -1.0);
        }
    }
    const nx_json_t *scripts = nx_json_get(root, "scripts");
    if (scripts && nx_json_is(scripts, NX_JSON_ARR)) {
        for (size_t i = 0; i < scripts->n; ++i) {
            const nx_json_t *v = nx_json_at(scripts, i);
            if (v && nx_json_is(v, NX_JSON_STR)) add(nx_json_str(v), "script", RequestKind::Script, -1.0);
        }
    }
    const nx_json_t *requests = nx_json_get(root, "requests");
    if (requests && nx_json_is(requests, NX_JSON_ARR)) {
        for (size_t i = 0; i < requests->n; ++i) {
            const nx_json_t *v = nx_json_at(requests, i);
            if (!v) continue;
            const nx_json_t *u = nx_json_get(v, "url");
            if (!u || !nx_json_is(u, NX_JSON_STR)) continue;
            const nx_json_t *in = nx_json_get(v, "initiator");
            add(nx_json_str(u), in && nx_json_is(in, NX_JSON_STR) ? nx_json_str(in) : "",
                RequestKind::Other, -1.0);
        }
    }
    nx_json_free(root);
    return out;
}

std::vector<Request> requests_from_html(const std::string &html,
                                        const std::string &base_url) {
    std::vector<Request> out;
    std::set<std::string> seen;
    size_t sequence = 0;
    size_t p = 0;
    while (p < html.size()) {
        const size_t src = html.find("src=", p);
        const size_t href_at = html.find("href=", p);
        if (src == std::string::npos && href_at == std::string::npos) break;
        p = src == std::string::npos ? href_at
                 : href_at == std::string::npos ? src : std::min(src, href_at);
        const bool href = html.compare(p, 5, "href=") == 0;
        p += href ? 5 : 4;
        if (p >= html.size()) break;
        char quote = html[p];
        if (quote == '\'' || quote == '"') ++p;
        else quote = 0;
        size_t e = p;
        if (quote) {
            while (e < html.size() && html[e] != quote) ++e;
        } else {
            while (e < html.size() && !std::isspace(static_cast<unsigned char>(html[e])) &&
                   html[e] != '>' && html[e] != '<') ++e;
        }
        if (e > p) {
            const std::string url = html.substr(p, e - p);
            const RequestKind kind = kind_from_url(url);
            if (kind != RequestKind::Other) {
                append_candidate(out, seen, url, base_url, "", kind, -1.0, sequence);
            }
        }
        p = e + (e < html.size() ? 1 : 0);
    }
    return out;
}

#if !defined(__APPLE__)
bool native_available() { return false; }
Inspection inspect_browser(const std::string &, const std::string &, int, std::string &error) {
    error = "browser adapter is only available on macOS";
    return Inspection();
}
Response native_fetch(Request &, const std::string &, int) {
    Response r; r.error = "network adapter is only available on macOS"; return r;
}
std::string read_browser_cookies(const std::string &, const std::string &,
                                 const std::string &, std::string &error) {
    error = "browser cookie reader is only available on macOS";
    return "";
}
#endif

} // namespace nxweb
