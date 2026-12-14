#include <cstdio>
#include "validate_ranges_types.hpp"
#include "validate_ranges_gen.cpp"

static void show(const char *t, const sim::Config &c) {
    std::vector<sim::Issue> e;
    sim::validate(c, e);
    std::printf("[%s]\n", t);
    for (auto &i : e) std::printf("  ! %s\n", i.text.c_str());
    std::printf("  errors=%zu\n\n", e.size());
}

int main() {
    sim::Config ok; ok.ruleWeights = {{"cohesion", 1}};
    show("valid", ok);
    sim::Config bad;
    bad.fps = 121; bad.spaceSize = 99; bad.count = 501; bad.maxSpeed = 0;
    bad.maxAcceleration = 501; bad.sightRange = 60; bad.separationRange = -1;
    bad.ruleWeights = {{"alignment", -0.5}, {"separation", 1001}};
    show("invalid", bad);
    // (0,1) の小数: int に落として 0 にすると「0 より大きい」が通ってしまう
    show("fraction", sim::Config::from(60, 1000, 100, 0.5, 0.5, 0.5, 0.5));
}