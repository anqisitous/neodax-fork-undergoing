// logic.cpp — 蓋然的論理回路の実装。
#include "logic.hpp"
#include <algorithm>
#include <cmath>

namespace logic {

const std::vector<std::string> ROLES = {"head", "mid", "tail", "conj"};
const double FLOOR = 0.05;

//証拠を 0..1 にクランプする。
static double clamp01(double e) {
    if (e < 0.0) return 0.0;
    if (e > 1.0) return 1.0;
    return e;
}

double noisy_or(const std::vector<double>& evidences) {
    double p = 1.0;
    for (double e : evidences) p *= (1.0 - clamp01(e));
    return 1.0 - p;
}

double noisy_and(const std::vector<double>& evidences) {
    double p = 1.0;
    for (double e : evidences) p *= clamp01(e);
    return p;
}

CharLogic::CharLogic() {
    for (const auto& r : ROLES) pos_count_[r] = {};
}

//地図から値を取り出す。なければ 0。
static int map_get(const std::map<std::string, int>& m, const std::string& k) {
    auto it = m.find(k);
    return it != m.end() ? it->second : 0;
}

//役割ごとの文字カウントを取り出す。なければ 0。
static int pos_get(const std::map<std::string, std::map<std::string, int>>& pc,
                   const std::string& role, const std::string& ch) {
    auto rit = pc.find(role);
    if (rit == pc.end()) return 0;
    return map_get(rit->second, ch);
}

void CharLogic::learn_word(const std::string& w, bool clause_head,
                           const std::string& conj_tail) {
    if (w.empty()) return;
    word_set_.insert(w);
    auto chars = utf8_chars(w);
    for (const auto& ch : chars) char_total_[ch]++;
    const std::string head = chars.front();
    const std::string tail = chars.back();
    pos_count_["head"][head]++;
    pos_count_["tail"][tail]++;
    // 中間の文字 (2 文字以下なら全体)。Python の w[1:-1] or w に相当。
    if (chars.size() <= 2) {
        for (const auto& ch : chars) pos_count_["mid"][ch]++;
    } else {
        for (size_t i = 1; i + 1 < chars.size(); i++)
            pos_count_["mid"][chars[i]]++;
    }
    if (clause_head) clause_head_count_[head]++;
    if (!conj_tail.empty() && utf8_ends_with(w, conj_tail)) {
        for (const auto& ch : utf8_chars(conj_tail)) pos_count_["conj"][ch]++;
    }
}

const std::map<std::string, std::set<std::string>>& CharLogic::learn_conjugation(
    const std::vector<std::string>& words) {
    // Python: ws = sorted(self.word_set & set(words) or words)
    // 積集合が空なら words 自体を使う。
    std::set<std::string> word_set(words.begin(), words.end());
    std::vector<std::string> inter;
    for (const auto& w : word_set_) {
        if (word_set.count(w)) inter.push_back(w);
    }
    const std::vector<std::string>& ws_src = inter.empty() ? words : inter;
    std::vector<std::string> ws = ws_src;
    std::sort(ws.begin(), ws.end());

    for (size_t i = 0; i < ws.size(); i++) {
        for (size_t j = i + 1; j < ws.size(); j++) {
            const std::string& a = ws[i];
            const std::string& b = ws[j];
            auto ca = utf8_chars(a);
            auto cb = utf8_chars(b);
            if (ca.size() >= 2 && cb.size() >= 2 && ca[0] == cb[0]) {
                size_t k = std::min(ca.size(), cb.size());
                size_t stem = 0;
                while (stem < k && ca[stem] == cb[stem]) stem++;
                if (stem >= 1 && stem < ca.size() && stem < cb.size()) {
                    std::string stem_str;
                    for (size_t s = 0; s < stem; s++) stem_str += ca[s];
                    std::string a_tail, b_tail;
                    for (size_t s = stem; s < ca.size(); s++) a_tail += ca[s];
                    for (size_t s = stem; s < cb.size(); s++) b_tail += cb[s];
                    conj_[stem_str].insert(a_tail);
                    conj_[stem_str].insert(b_tail);
                }
            }
        }
    }
    return conj_;
}

std::vector<std::pair<std::string, double>> CharLogic::conjugate(
    const std::string& stem) const {
    auto it = conj_.find(stem);
    if (it == conj_.end()) return {};
    std::vector<std::pair<std::string, double>> out;
    for (const auto& t : it->second) {
        out.emplace_back(t, word_score(stem + t));
    }
    std::sort(out.begin(), out.end(),
              [](const auto& a, const auto& b) { return a.second > b.second; });
    return out;
}

double CharLogic::gate(const std::string& ch, const std::string& role,
                       const GateContext& ctx) const {
    int total = map_get(char_total_, ch);
    double t = total > 0 ? (double)total : 1.0;
    std::vector<double> ev;

    //場合分け 1: 役割ごとの基本証拠
    double base = (double)pos_get(pos_count_, role, ch) / t;
    ev.push_back(base);

    //場合分け 2: 文節先頭かどうかで語頭証拠を補強
    if (role == "head" && ctx.clause_head) {
        ev.push_back((double)map_get(clause_head_count_, ch) / t);
    }

    //場合分け 3: 前後の文字種による文脈証拠
    if (role == "mid" && ctx.has_prev && ctx.prev != ch) {
        //隣接異文字で語中の可能性を補強
        ev.push_back(0.3 * (double)pos_get(pos_count_, "mid", ch) / t);
    }
    if (role == "tail" && !ctx.has_next) {
        //文末に近いなら語尾証拠を補強
        ev.push_back(0.5 * (double)pos_get(pos_count_, "tail", ch) / t);
    }
    if (role == "conj" && ctx.after_stem) {
        ev.push_back((double)pos_get(pos_count_, "conj", ch) / t);
    }

    return std::min(1.0, noisy_or(ev));
}

std::map<std::string, double> CharLogic::requirements(
    const std::string& ch, const GateContext& ctx) const {
    std::map<std::string, double> out;
    for (const auto& r : ROLES) {
        double g = gate(ch, r, ctx);
        out[r] = std::round(g * 1000.0) / 1000.0;  // 小数第 3 位に丸める
    }
    return out;
}

double CharLogic::word_score(const std::string& w, const GateContext& ctx) const {
    if (w.empty()) return 0.0;
    auto chars = utf8_chars(w);
    std::vector<double> ev;
    for (size_t i = 0; i < chars.size(); i++) {
        const std::string& ch = chars[i];
        GateContext c;
        // Python の Precedence に合わせる:
        //   ctx.get("clause_head", False) if ctx else False and i == 0
        // ctx があれば ctx の値、なければ False (i == 0 はデッドコード)。
        c.clause_head = ctx.clause_head;
        c.has_prev = (i > 0);
        if (i > 0) c.prev = chars[i - 1];
        c.has_next = (i + 1 < chars.size());
        if (i + 1 < chars.size()) c.next = chars[i + 1];
        c.after_stem = ctx.after_stem;
        double best = 0.0;
        for (const auto& r : ROLES) best = std::max(best, gate(ch, r, c));
        ev.push_back(best);
    }
    std::vector<double> floored;
    for (double e : ev) floored.push_back(std::max(e, FLOOR));
    return noisy_and(floored);
}

}  // namespace logic
