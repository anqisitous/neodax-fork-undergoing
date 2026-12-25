#pragma once

#include <array>
#include <string_view>

namespace essay_categories {
enum class Signal : unsigned char {
    scan, despair, progress, thought, failure, rewrite, case_split,
    fact, useful, here, critique, judgment, term, explore, jealousy, count
};

// Decode gate: category signal -> visible Japanese label.
constexpr std::string_view decode(Signal in) {
    switch (in) {
        case Signal::scan: return "走査";
        case Signal::despair: return "絶望";
        case Signal::progress: return "進む";
        case Signal::thought: return "思考";
        case Signal::failure: return "失敗";
        case Signal::rewrite: return "読み替え";
        case Signal::case_split: return "場合分け";
        case Signal::fact: return "事実";
        case Signal::useful: return "有用";
        case Signal::here: return "ここでは";
        case Signal::critique: return "批判";
        case Signal::judgment: return "判断";
        case Signal::term: return "用語";
        case Signal::explore: return "探究";
        case Signal::jealousy: return "嫉妬";
        case Signal::count: break;
    }
    return {};
}

// Signal bus and output collector are the circuit's fixed wiring.
inline constexpr auto signals = std::array{
    Signal::scan, Signal::despair, Signal::progress, Signal::thought,
    Signal::failure, Signal::rewrite, Signal::case_split, Signal::fact,
    Signal::useful, Signal::here, Signal::critique, Signal::judgment,
    Signal::term, Signal::explore, Signal::jealousy
};

constexpr auto collect() {
    std::array<std::string_view, signals.size()> out{};
    for (std::size_t wire = 0; wire < signals.size(); ++wire)
        out[wire] = decode(signals[wire]);
    return out;
}

inline constexpr auto all = collect();
inline constexpr std::string_view failure_head_prefix = "失敗_";
// LLM/chain row input gate: a label on the word connection selects a signal.
constexpr Signal trigger(std::string_view label) {
    if (label.size() >= failure_head_prefix.size() &&
        label.substr(0, failure_head_prefix.size()) == failure_head_prefix)
        return Signal::failure;
    for (std::size_t wire = 0; wire < signals.size(); ++wire)
        if (decode(signals[wire]) == label) return signals[wire];
    return Signal::count;
}
inline constexpr auto scan = all[0];
inline constexpr auto despair = all[1];
inline constexpr auto progress = all[2];
inline constexpr auto thought = all[3];
inline constexpr auto failure = all[4];
inline constexpr auto rewrite = all[5];
inline constexpr auto case_split = all[6];
inline constexpr auto fact = all[7];
inline constexpr auto useful = all[8];
inline constexpr auto here = all[9];
inline constexpr auto critique = all[10];
inline constexpr auto judgment = all[11];
inline constexpr auto term = all[12];
inline constexpr auto explore = all[13];
inline constexpr auto jealousy = all[14];
}
