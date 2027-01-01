#include "nx_video.hpp"

#include <cstdint>
#include <vector>
#include "nx_video_range_generated.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <limits>
#include <sstream>

namespace nxvideo {
namespace {

std::string trim(std::string s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

uint64_t parse_u64(const std::string &s, uint64_t fallback = 0) {
    char *end = nullptr;
    unsigned long long v = std::strtoull(s.c_str(), &end, 10);
    return end && end != s.c_str() ? static_cast<uint64_t>(v) : fallback;
}

double parse_double(const std::string &s, double fallback = 0.0) {
    char *end = nullptr;
    double v = std::strtod(s.c_str(), &end);
    return end && end != s.c_str() ? v : fallback;
}

bool starts_with(const std::string &s, const std::string &prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

std::string xml_attribute(const std::string &tag, const std::string &name) {
    for (char quote : { '\"', '\'' }) {
        const std::string needle = name + "=" + std::string(1, quote);
        size_t p = tag.find(needle);
        if (p == std::string::npos) continue;
        p += needle.size();
        size_t e = tag.find(quote, p);
        if (e != std::string::npos) return tag.substr(p, e - p);
    }
    return "";
}

std::string xml_text(const std::string &block, const std::string &tag) {
    const std::string open = "<" + tag + ">", close = "</" + tag + ">";
    size_t b = block.find(open), e = std::string::npos;
    if (b != std::string::npos) {
        b += open.size();
        e = block.find(close, b);
    }
    return b == std::string::npos || e == std::string::npos ? "" : trim(block.substr(b, e - b));
}

Playlist parse_mpd_playlist(const std::string &base_url, const std::string &text) {
    Playlist out;
    out.url = base_url;
    double next_start = 0.0;
    auto parse_block = [&](const std::string &block, const std::string &block_base) {
        std::string base = block_base;
        const std::string base_text = xml_text(block, "BaseURL");
        if (!base_text.empty()) base = nxweb::resolve_url(base, base_text);
        size_t p = 0;
        while ((p = block.find("<SegmentURL", p)) != std::string::npos) {
            size_t e = block.find('>', p);
            if (e == std::string::npos) break;
            const std::string tag = block.substr(p, e - p + 1);
            p = e + 1;
            const std::string media = xml_attribute(tag, "media");
            if (media.empty()) continue;
            Segment segment;
            segment.url = nxweb::resolve_url(base, media);
            segment.sequence = out.segments.size();
            segment.start_seconds = next_start;
            const std::string range = xml_attribute(tag, "mediaRange");
            const size_t dash = range.find('-');
            if (dash != std::string::npos) {
                const uint64_t first = parse_u64(range.substr(0, dash));
                const uint64_t last = parse_u64(range.substr(dash + 1), first);
                segment.has_byte_range = true;
                segment.offset = first;
                segment.length = last >= first ? last - first + 1 : 0;
            }
            segment.duration_seconds = parse_double(xml_attribute(tag, "duration"));
            next_start += segment.duration_seconds;
            out.segments.push_back(std::move(segment));
        }
    };

    size_t p = 0;
    while ((p = text.find("<Representation", p)) != std::string::npos) {
        size_t e = text.find("</Representation>", p);
        if (e == std::string::npos) break;
        parse_block(text.substr(p, e - p), base_url);
        p = e + 17;
    }
    if (out.segments.empty()) parse_block(text, base_url);
    return out;
}

// gen で作った NxVideoRange を範囲値の表現に使う。手書きの別型を
// 動画計画に持たせず、spec と実行計画を同じ値で結ぶ。
nxweb::Request generated_range(const std::string &id, const std::string &url,
                               int priority, uint64_t offset, uint64_t length,
                               size_t max_bytes, double seconds) {
    NxVideoRange range;
    range.offset = offset;
    range.length = length;
    range.flags = 1;
    return nxweb::make_range_request(id, url, nxweb::RequestKind::Segment,
                                     priority, range.offset, range.length,
                                     max_bytes, seconds);
}

} // namespace

Playlist parse_hls_playlist(const std::string &base_url, const std::string &text) {
    if (text.find("<MPD") != std::string::npos)
        return parse_mpd_playlist(base_url, text);
    Playlist out;
    out.url = base_url;
    std::istringstream input(text);
    std::string line;
    double next_duration = 0.0;
    double next_start = 0.0;
    uint64_t next_range_length = 0;
    uint64_t next_range_offset = 0;
    bool have_range = false;
    bool range_offset_explicit = false;
    uint64_t previous_range_end = 0;

    while (std::getline(input, line)) {
        line = trim(line);
        if (line.empty()) continue;
        if (starts_with(line, "#EXT-X-MEDIA-SEQUENCE:")) {
            out.media_sequence = parse_u64(trim(line.substr(22)));
            continue;
        }
        if (starts_with(line, "#EXTINF:")) {
            std::string value = trim(line.substr(8));
            size_t comma = value.find(',');
            if (comma != std::string::npos) value.resize(comma);
            next_duration = parse_double(value);
            continue;
        }
        if (starts_with(line, "#EXT-X-BYTERANGE:")) {
            std::string value = trim(line.substr(17));
            size_t at = value.find('@');
            if (at == std::string::npos) {
                next_range_length = parse_u64(value);
                next_range_offset = have_range ? previous_range_end : 0;
            } else {
                next_range_length = parse_u64(value.substr(0, at));
                next_range_offset = parse_u64(value.substr(at + 1));
                range_offset_explicit = true;
            }
            have_range = true;
            continue;
        }
        if (line[0] == '#') continue;

        Segment segment;
        segment.url = nxweb::resolve_url(base_url, line);
        segment.sequence = out.media_sequence + out.segments.size();
        segment.start_seconds = next_start;
        segment.duration_seconds = next_duration;
        segment.has_byte_range = have_range;
        if (have_range) {
            segment.offset = next_range_offset;
            segment.length = next_range_length;
            previous_range_end = next_range_offset + next_range_length;
        }
        out.segments.push_back(std::move(segment));
        next_start += next_duration;
        next_duration = 0.0;
        have_range = false;
        range_offset_explicit = false;
        next_range_length = 0;
        next_range_offset = 0;
    }
    (void)range_offset_explicit;
    return out;
}

size_t current_segment_index(const Playlist &playlist,
                             uint64_t current_offset,
                             uint64_t current_sequence,
                             double current_seconds) {
    const auto &segments = playlist.segments;
    if (segments.empty()) return 0;
    if (current_sequence != std::numeric_limits<uint64_t>::max()) {
        for (size_t i = 0; i < segments.size(); ++i)
            if (segments[i].sequence == current_sequence) return i;
        if (current_sequence >= playlist.media_sequence) {
            const uint64_t index = current_sequence - playlist.media_sequence;
            if (index < segments.size()) return static_cast<size_t>(index);
        }
        return 0;
    }
    if (current_seconds >= 0.0) {
        size_t fallback = 0;
        for (size_t i = 0; i < segments.size(); ++i) {
            if (segments[i].start_seconds <= current_seconds) fallback = i;
            if (current_seconds >= segments[i].start_seconds &&
                (segments[i].duration_seconds <= 0.0 ||
                 current_seconds < segments[i].start_seconds + segments[i].duration_seconds))
                return i;
        }
        return fallback;
    }
    if (current_offset != 0) {
        bool any_range = false;
        for (const Segment &s : segments) if (s.has_byte_range) any_range = true;
        if (any_range) {
            for (size_t i = 0; i < segments.size(); ++i) {
                const Segment &s = segments[i];
                if (!s.has_byte_range) continue;
                if (current_offset >= s.offset &&
                    (s.length == 0 || current_offset < s.offset + s.length)) return i;
            }
        }
    }
    return 0;
}

nxweb::Request direct_range_request(const std::string &url,
                                    uint64_t current_offset,
                                    size_t bytes,
                                    double current_seconds) {
    if (bytes == 0) bytes = 16 * 1024;
    return generated_range("current-segment", url, 100, current_offset,
                           bytes, bytes, current_seconds);
}

std::vector<nxweb::Request> plan_requests(
    const std::string &url, const Playlist *playlist,
    uint64_t current_offset, uint64_t current_sequence,
    double current_seconds, size_t bytes_per_segment,
    size_t segment_count) {
    if (bytes_per_segment == 0) bytes_per_segment = 16 * 1024;
    if (segment_count == 0) segment_count = 1;
    if (!playlist || playlist->segments.empty())
        return {direct_range_request(url, current_offset, bytes_per_segment, current_seconds)};

    const size_t first = current_segment_index(*playlist, current_offset,
                                                current_sequence, current_seconds);
    std::vector<nxweb::Request> out;
    for (size_t n = 0; n < segment_count && first + n < playlist->segments.size(); ++n) {
        const Segment &segment = playlist->segments[first + n];
        uint64_t within = 0;
        if (n == 0 && segment.has_byte_range && current_offset >= segment.offset)
            within = current_offset - segment.offset;
        if (segment.length && within >= segment.length) continue;
        uint64_t length = bytes_per_segment;
        if (segment.length && segment.length - within < length)
            length = segment.length - within;
        const uint64_t offset = segment.has_byte_range ? segment.offset + within : within;
        nxweb::Request request = generated_range(
            "segment-" + std::to_string(segment.sequence), segment.url,
            n == 0 ? 100 : 95 - static_cast<int>(n), offset, length,
            bytes_per_segment, n == 0 ? current_seconds : -1.0);
        request.sequence = n;
        out.push_back(std::move(request));
    }
    if (out.empty()) out.push_back(direct_range_request(url, current_offset,
                                                         bytes_per_segment, current_seconds));
    return out;
}

} // namespace nxvideo
