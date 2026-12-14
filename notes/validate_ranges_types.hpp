// 型だけの受け渡し。判定も順序ももたない (そこは .node が持つ)。
#pragma once
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace sim {

// 入力の型。切捨てはここ 1 か所で決める (各手順は int / double をそのまま読む)。
// (0,1) の小数を int に落とすと 0 になり、「0 より大きい」が崩れるため。
struct Config {
    int fps = 60, spaceSize = 1000, count = 100;
    double maxSpeed = 1, maxAcceleration = 1, sightRange = 100, separationRange = 20;
    std::map<std::string, double> ruleWeights;

    static Config from(double fps0, double spaceSize0, double count0, double maxSpeed0,
                       double maxAcceleration0, double sightRange0, double separationRange0) {
        return Config{to_int(fps0), to_int(spaceSize0), to_int(count0), maxSpeed0,
                      maxAcceleration0, sightRange0, separationRange0, {}};
    }
    static int to_int(double v) { return v < 0 ? -1 : (int)v; }
};

struct Issue { std::string_view field; std::string text; };

struct Report {
    std::vector<Issue> &out;
    void operator()(bool ok, std::string_view field, std::string_view kb) const {
        if (!ok) out.push_back({field, std::string(kb)});
    }
};

} // namespace sim