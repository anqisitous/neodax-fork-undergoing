#include "../nx_web.hpp"
#include "../nx_video.hpp"
#include "../nx_video_range_generated.hpp"

#include <cassert>
#include <chrono>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <vector>

int main() {
    using namespace nxweb;
    using namespace nxvideo;

    const std::string text =
        "#EXTM3U\n"
        "#EXT-X-MEDIA-SEQUENCE:42\n"
        "#EXTINF:4.0,\n"
        "seg0.ts\n"
        "#EXTINF:4.0,\n"
        "#EXT-X-BYTERANGE:100@1000\n"
        "seg1.ts\n";
    Playlist playlist = parse_hls_playlist("https://example.test/path/index.m3u8", text);
    assert(playlist.media_sequence == 42);
    assert(playlist.segments.size() == 2);
    assert(playlist.segments[0].sequence == 42);
    assert(playlist.segments[1].sequence == 43);
    assert(playlist.segments[1].url == "https://example.test/path/seg1.ts");

    std::vector<Request> planned = plan_requests(
        playlist.url, &playlist, 1050, std::numeric_limits<uint64_t>::max(), -1.0, 32, 1);
    assert(planned.size() == 1);
    assert(planned[0].url == "https://example.test/path/seg1.ts");
    assert(planned[0].offset == 1050);
    assert(planned[0].length == 32);
    assert(planned[0].max_bytes == 32);

    const std::string mpd =
        "<MPD><Representation><BaseURL>video/</BaseURL><SegmentList>"
        "<SegmentURL media=\"a.m4s\" mediaRange=\"100-199\"/>"
        "<SegmentURL media=\"b.m4s\"/>"
        "</SegmentList></Representation></MPD>";
    Playlist dash = parse_hls_playlist("https://example.test/path/manifest.mpd", mpd);
    assert(dash.segments.size() == 2);
    assert(dash.segments[0].url == "https://example.test/path/video/a.m4s");
    assert(dash.segments[0].has_byte_range);
    assert(dash.segments[0].offset == 100 && dash.segments[0].length == 100);

    Request direct = direct_range_request("https://example.test/movie.mp4", 123, 32);
    assert(direct.offset == 123 && direct.length == 32 && direct.max_bytes == 32);

    NxVideoRange range;
    range.offset = 1050;
    range.length = 32;
    range.flags = 1;
    const std::vector<uint8_t> bytes = range.serialize();
    NxVideoRange decoded;
    assert(decoded.parse(bytes.data(), bytes.size()));
    assert(decoded.offset == 1050 && decoded.length == 32 && decoded.flags == 1);

    Request old_request;
    old_request.id = "old";
    old_request.kind = RequestKind::Resource;
    old_request.priority = 1;
    old_request.state = RequestState::Running;
    old_request.started_at = std::chrono::steady_clock::now() - std::chrono::seconds(3);
    Request new_request;
    new_request.id = "new";
    new_request.kind = RequestKind::Resource;
    new_request.priority = 2;
    new_request.state = RequestState::Running;
    new_request.started_at = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    Request pending;
    pending.id = "pending";
    pending.kind = RequestKind::Script;
    pending.priority = 0;
    Request current;
    current.id = "current";
    current.kind = RequestKind::Segment;
    current.priority = 100;
    current.state = RequestState::Running;
    RequestScheduler scheduler({old_request, new_request, pending, current});
    // scheduler は priority 順に並べるが、id で対象を特定できる。
    for (Request &r : scheduler.requests()) {
        if (r.id == "old") { r.state = RequestState::Running; r.started_at = old_request.started_at; }
        if (r.id == "new") { r.state = RequestState::Running; r.started_at = new_request.started_at; }
        if (r.id == "current") r.state = RequestState::Running;
    }
    scheduler.cancel_lower_priority("current");
    uint64_t old_order = 0, new_order = 0;
    for (const Request &r : scheduler.requests()) {
        if (r.id == "old") old_order = r.cancellation_order;
        if (r.id == "new") new_order = r.cancellation_order;
        if (r.id == "current") assert(!r.cancelled->load());
        else assert(r.cancelled->load());
    }
    // early（開始が早い）= 長く実行中なので、old を先に取消す。
    assert(old_order > 0 && new_order > old_order);

    Request current_run = direct_range_request("https://example.test/current.mp4", 0, 4);
    Request other_run;
    other_run.id = "other";
    other_run.url = "https://example.test/other.js";
    other_run.kind = RequestKind::Script;
    other_run.priority = 1;
    ScheduleOptions schedule_options;
    schedule_options.max_in_flight = 2;
    RequestScheduler running_scheduler({other_run, current_run}, schedule_options);
    int other_calls = 0;
    const int run_rc = running_scheduler.run([&](Request &r) -> Response {
        if (r.kind == RequestKind::Segment) {
            Response response;
            response.status = 206;
            response.body = "curr";
            return response;
        }
        ++other_calls;
        while (!r.cancelled->load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        Response response;
        response.error = "cancelled";
        return response;
    });
    assert(run_rc == 0 && other_calls == 0);
    assert(running_scheduler.requests()[0].state == RequestState::Succeeded);

    std::vector<Request> html = requests_from_html(
        "<a href='movie.mp4'>movie</a><script src='app.js'></script>",
        "https://example.test/index.html");
    assert(html.size() == 2);
    assert(html[0].kind == RequestKind::Segment);
    assert(html[1].kind == RequestKind::Script);

    const std::string youtube_json = R"json({"requests":[
        {"url":"https://rr.example.googlevideo.com/videoplayback?x=1","initiator":"fetch"},
        {"url":"https://www.youtube.com/youtubei/v1/player?key=x","initiator":"fetch"},
        {"url":"https://www.youtube.com/watch?v=jNQXAC9IVRw","initiator":"fetch"}
    ]})json";
    const std::vector<Request> youtube = requests_from_json(
        youtube_json, "https://www.youtube.com/watch?v=jNQXAC9IVRw");
    assert(youtube.size() == 2);
    assert(youtube[0].kind == RequestKind::Segment);
    assert(youtube[1].kind == RequestKind::Resource);

    std::cout << "nx_web_test: ok\n";
    return 0;
}
