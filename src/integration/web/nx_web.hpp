#ifndef NX_WEB_HPP
#define NX_WEB_HPP

/*
 * nx_web — ブラウザから見える通信を「読む前に計画する」部品。
 *
 * webfetch.cpp の HTML 読みとは別に、ここはバイト範囲と依頼の状態を持つ。
 *   Request  1 回の通信。offset/length は Range ヘッダにも使う。
 *   Scheduler  計画を先に全部作り、現在の依頼を優先して実行する。
 *   native   macOS の WKWebView / NSURLSession / ブラウザ Cookie DB。
 *
 * Cookie の値はログや標準出力に書かない。cookie.tsv も既存形式の hex 列だけ。
 */

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace nxweb {

enum class RequestKind { Page, Playlist, Segment, Script, Resource, Other };
enum class RequestState { Pending, Running, Succeeded, Failed, Cancelled };

struct Response {
    int status = 0;
    std::string body;
    std::string effective_url;
    std::string content_type;
    std::string error;
    bool truncated = false;
};

struct Request {
    std::string id;
    std::string url;
    RequestKind kind = RequestKind::Other;
    RequestState state = RequestState::Pending;
    int priority = 0;                 /* 大きいほど先。Segment を 100 にする */
    uint64_t sequence = 0;            /* 同 priority の記載順 */
    uint64_t offset = 0;              /* Range の開始バイト */
    uint64_t length = 0;              /* Range のバイト数。0 なら範囲指定なし */
    size_t max_bytes = 256 * 1024;    /* 受け取ってもよい先頭バイト数 */
    double position_seconds = -1.0;   /* JS の video.currentTime (不明なら -1) */
    std::chrono::steady_clock::time_point started_at{};
    uint64_t cancellation_order = 0;  /* 0 でないほど後から取消対象になった */
    std::shared_ptr<std::atomic<bool>> cancelled =
        std::make_shared<std::atomic<bool>>(false);
    Response response;
};

struct Inspection {
    std::string url;
    std::string html;
    std::string json;
    std::vector<Request> candidates;
};

struct ScheduleOptions {
    size_t max_in_flight = 2;
    bool cancel_lower_priority = true;
};

/* 計画を並び替え、実行中の低優先度依頼も取消フラグを立てる。 */
class RequestScheduler {
public:
    explicit RequestScheduler(std::vector<Request> requests,
                              ScheduleOptions options = {});

    std::vector<Request> &requests() { return requests_; }
    const std::vector<Request> &requests() const { return requests_; }

    /* 未実行のものを先に消す。keep_id 以外の Pending を Cancelled にする。 */
    size_t cancel_pending(const std::string &keep_id = "");
    /* 実行中のものには cancelled フラグを立てる。early（開始が早い＝長く実行中）から。 */
    size_t cancel_running(const std::string &keep_id = "");
    /* 低優先度の未実行分を先に消し、実行中分は oldest first で取消対象にする。 */
    size_t cancel_lower_priority(const std::string &keep_id);

    /* fetch は Request.cancelled を見て実際の通信を止められること。 */
    int run(const std::function<Response(Request &)> &fetch, FILE *log = nullptr);

    static const char *kind_name(RequestKind kind);
    static const char *state_name(RequestState state);

private:
    std::vector<Request> requests_;
    ScheduleOptions options_;
    uint64_t cancel_counter_ = 0;
};

std::string host_of(const std::string &url);
std::string resolve_url(const std::string &base, const std::string &relative);
std::string hex_encode(const std::string &s);
std::string hex_decode(const std::string &s);
std::string hex_maybe(const std::string &s);

std::map<std::string, std::string> load_cookie_tsv(const std::string &path);
std::string cookie_for_url(const std::string &url,
                           const std::map<std::string, std::string> &cookies);
std::string browser_path_from_file(const std::string &path = "browser_path.tsv");

/* JS が返した JSON / HTML のフォールバックから、通信候補を先に作る。 */
std::vector<Request> requests_from_json(const std::string &json,
                                        const std::string &base_url);
std::vector<Request> requests_from_html(const std::string &html,
                                        const std::string &base_url);
Request make_range_request(const std::string &id, const std::string &url,
                           RequestKind kind, int priority, uint64_t offset,
                           uint64_t length, size_t max_bytes,
                           double position_seconds = -1.0);
bool looks_like_playlist(const std::string &url, const std::string &body = "",
                         const std::string &content_type = "");

/* macOS アダプタ。非 macOS では false/空を返す。 */
bool native_available();
Inspection inspect_browser(const std::string &url, const std::string &cookie,
                           int timeout_seconds, std::string &error);
Response native_fetch(Request &request, const std::string &cookie,
                      int timeout_seconds);

/* ブラウザ app / Cookies DB から cookie.tsv を作る。値を標準出力しない。 */
std::string read_browser_cookies(const std::string &app_or_db_path,
                                 const std::string &host_filter,
                                 const std::string &output_path,
                                 std::string &error);

/* GUI と CLI の共通入口。引数は neodax の argv そのまま。 */
int web_scrape_command(int argc, char **argv, FILE *out, bool video_mode);
int browser_cookie_command(int argc, char **argv, FILE *out);

} // namespace nxweb

extern "C" int nx_web_scrape_command(int argc, char **argv, FILE *out);
extern "C" int nx_video_scrape_command(int argc, char **argv, FILE *out);
extern "C" int nx_browser_cookie_command(int argc, char **argv, FILE *out);

#endif /* NX_WEB_HPP */
