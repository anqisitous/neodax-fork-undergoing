#include "validate_ranges_range.hpp"

#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

static int failures = 0;

static void print_errors(
    const char* label,
    const std::vector<sim::Issue>& errors) {
    std::printf(
        "[%s] errors=%zu\n",
        label,
        errors.size());
    for (const auto& issue :
         errors) {
        std::printf(
            "  ! %s\n",
            issue.text.c_str());
    }
}

static void expect_count(
    const char* label,
    const sim::Config& c,
    std::size_t want) {
    std::vector<sim::Issue> errors;
    sim::validate(
        c,
        errors);
    print_errors(
        label,
        errors);
    if (errors.size() == want) {
        return;
    }
    std::printf(
        "FAIL %s: want %zu got %zu\n",
        label,
        want,
        errors.size());
    ++failures;
}

static void expect_text(
    const std::vector<sim::Issue>& errors,
    std::size_t at,
    const char* want) {
    if (at >= errors.size()) {
        std::printf(
            "FAIL missing message %zu\n",
            at);
        ++failures;
        return;
    }
    if (errors[at].text == want) {
        return;
    }
    std::printf(
        "FAIL message %zu\n  got  %s\n  want %s\n",
        at,
        errors[at].text.c_str(),
        want);
    ++failures;
}

int main() {
    sim::Config valid;
    valid.ruleWeights = {
        {"cohesion", 1.0},
    };
    expect_count(
        "valid",
        valid,
        0);

    sim::Config bad;
    bad.fps = 121;
    bad.spaceSize = 99;
    bad.count = 501;
    bad.maxSpeed = 0.0;
    bad.maxAcceleration = 501.0;
    bad.sightRange = 60.0;
    bad.separationRange = -1.0;
    bad.ruleWeights = {
        {"alignment", -0.5},
        {"separation", 1001.0},
    };

    std::vector<sim::Issue> errors;
    sim::validate(
        bad,
        errors);
    print_errors(
        "bad",
        errors);

    const char* expected[] = {
        "FPS は 1 以上 120 以下",
        "空間サイズは 100 以上 2000 以下",
        "個体数は 1 以上 500 以下",
        "最大速度は 0 より大きく 500 以下",
        "最大加速度は 0 より大きく 500 以下",
        "視界範囲は 0 より大きく、空間サイズの半分以下",
        "分離距離は 0 より大きく、視界範囲以下",
        "alignment の重みは 0 以上 1000 以下",
        "separation の重みは 0 以上 1000 以下",
    };

    if (errors.size() != 9) {
        std::printf(
            "FAIL bad count: want 9 got %zu\n",
            errors.size());
        ++failures;
    }

    for (std::size_t i = 0;
         i < 9;
         ++i) {
        expect_text(
            errors,
            i,
            expected[i]);
    }

    sim::Config fraction;
    fraction.maxSpeed = 0.5;
    fraction.maxAcceleration = 0.5;
    fraction.sightRange = 0.5;
    fraction.separationRange = 0.5;
    fraction.ruleWeights = {
        {"cohesion", 0.0},
    };
    expect_count(
        "fraction",
        fraction,
        0);

    sim::Config sight_half;
    sight_half.spaceSize = 201;
    sight_half.sightRange = 100.5;
    expect_count(
        "sight-half",
        sight_half,
        1);

    sim::Config separation_double;
    separation_double.sightRange = 20.5;
    separation_double.separationRange = 20.5;
    expect_count(
        "separation-double",
        separation_double,
        0);

    if (failures != 0) {
        std::printf(
            "RESULT FAIL %d\n",
            failures);
        return 1;
    }

    std::printf(
        "RESULT PASS\n");
    return 0;
}
