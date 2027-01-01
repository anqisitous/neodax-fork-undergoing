#ifndef NX_VIDEO_HPP
#define NX_VIDEO_HPP

/*
 * nx_video — 動画専用のセグメント読解。
 *
 * PDF の view とは分ける。ここで持つのは「いまどこを読んでいるか」だけ。
 *   Segment  playlist 内の 1 セグメント (URL / byte range / 時間)
 *   Playlist HLS のメディア・シーケンスとセグメント列
 *   plan     現在位置を含むセグメントの先頭だけを Range 要求にする
 *
 * 前のセグメントをまとめて取らない。デフォルトは現セグメント 1 本、
 * 先頭 bytes バイトだけ。サーバが Range を無視しても max_bytes で打ち切る。
 */

#include "nx_web.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace nxvideo {

struct Segment {
    std::string url;
    uint64_t sequence = 0;
    uint64_t offset = 0;       /* セグメント内の byte range 開始 (不明なら 0) */
    uint64_t length = 0;       /* セグメントのバイト長。不明なら 0 */
    double start_seconds = 0.0;
    double duration_seconds = 0.0;
    bool has_byte_range = false;
};

struct Playlist {
    std::string url;
    uint64_t media_sequence = 0;
    std::vector<Segment> segments;
};

Playlist parse_hls_playlist(const std::string &base_url, const std::string &text);

/*
 * current_offset: 直接ファイルを読むときのバイト位置。
 * current_sequence: HLS の media sequence。未指定は UINT64_MAX。
 * current_seconds: JS の currentTime。未指定は -1。
 *
 * 戻り値は先に全部作った依頼列。先頭が現在位置のセグメントで、
 * 後ろに検査で見つかった候補を低優先度で置く。
 */
std::vector<nxweb::Request> plan_requests(
    const std::string &url, const Playlist *playlist,
    uint64_t current_offset, uint64_t current_sequence,
    double current_seconds, size_t bytes_per_segment,
    size_t segment_count = 1);

nxweb::Request direct_range_request(const std::string &url,
                                    uint64_t current_offset,
                                    size_t bytes,
                                    double current_seconds = -1.0);

/* 現在位置を含むセグメント index。見つからなければ 0。 */
size_t current_segment_index(const Playlist &playlist,
                             uint64_t current_offset,
                             uint64_t current_sequence,
                             double current_seconds);

} // namespace nxvideo

#endif /* NX_VIDEO_HPP */
