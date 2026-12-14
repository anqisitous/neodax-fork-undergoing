#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace sim {

struct Issue {
    std::string_view field;
    std::string text;
};

struct Config {
    int fps = 60;
    int spaceSize = 1000;
    int count = 100;
    double maxSpeed = 1.0;
    double maxAcceleration = 1.0;
    double sightRange = 100.0;
    double separationRange = 20.0;
    std::vector<
        std::pair<
            std::string,
            double>>
        ruleWeights;
};

struct Interval {
    std::string_view lo;
    std::string_view hi;
    bool lo_open;
};

struct Row {
    std::string_view field;
    std::string_view msg;
    Interval iv;
    bool each;
};

inline constexpr std::string_view k_fps =
    "fps";

inline constexpr std::string_view k_space =
    "spaceSize";

inline constexpr std::string_view k_count =
    "count";

inline constexpr std::string_view k_speed =
    "maxSpeed";

inline constexpr std::string_view k_accel =
    "maxAcceleration";

inline constexpr std::string_view k_sight =
    "sightRange";

inline constexpr std::string_view k_sep =
    "separationRange";

inline constexpr std::string_view k_weights =
    "ruleWeights";

inline constexpr std::string_view n0 =
    "0";

inline constexpr std::string_view n1 =
    "1";

inline constexpr std::string_view n100 =
    "100";

inline constexpr std::string_view n120 =
    "120";

inline constexpr std::string_view n500 =
    "500";

inline constexpr std::string_view n1000 =
    "1000";

inline constexpr std::string_view n2000 =
    "2000";

inline constexpr std::string_view n_half =
    "spaceSize/2";

inline constexpr std::string_view m_fps =
    "FPS は 1 以上 120 以下";

inline constexpr std::string_view m_space =
    "空間サイズは 100 以上 2000 以下";

inline constexpr std::string_view m_count =
    "個体数は 1 以上 500 以下";

inline constexpr std::string_view m_speed =
    "最大速度は 0 より大きく 500 以下";

inline constexpr std::string_view m_accel =
    "最大加速度は 0 より大きく 500 以下";

inline constexpr std::string_view m_sight =
    "視界範囲は 0 より大きく、空間サイズの半分以下";

inline constexpr std::string_view m_sep =
    "分離距離は 0 より大きく、視界範囲以下";

inline constexpr std::string_view m_weight =
    "の重みは 0 以上 1000 以下";

static constexpr Row rows[] = {
    {
        k_fps,
        m_fps,
        {
            n1,
            n120,
            false,
        },
        false,
    },
    {
        k_space,
        m_space,
        {
            n100,
            n2000,
            false,
        },
        false,
    },
    {
        k_count,
        m_count,
        {
            n1,
            n500,
            false,
        },
        false,
    },
    {
        k_speed,
        m_speed,
        {
            n0,
            n500,
            true,
        },
        false,
    },
    {
        k_accel,
        m_accel,
        {
            n0,
            n500,
            true,
        },
        false,
    },
    {
        k_sight,
        m_sight,
        {
            n0,
            n_half,
            true,
        },
        false,
    },
    {
        k_sep,
        m_sep,
        {
            n0,
            k_sight,
            true,
        },
        false,
    },
    {
        k_weights,
        m_weight,
        {
            n0,
            n1000,
            false,
        },
        true,
    },
};

inline constexpr std::size_t count_rows =
    sizeof(rows)
    /
    sizeof(rows[0]);

inline bool literal(
    std::string_view text,
    double& out) {
    if (text == n0) {
        out = 0.0;
        return true;
    }
    if (text == n1) {
        out = 1.0;
        return true;
    }
    if (text == n100) {
        out = 100.0;
        return true;
    }
    if (text == n120) {
        out = 120.0;
        return true;
    }
    if (text == n500) {
        out = 500.0;
        return true;
    }
    if (text == n1000) {
        out = 1000.0;
        return true;
    }
    if (text == n2000) {
        out = 2000.0;
        return true;
    }
    return false;
}

inline double field_value(
    const Config& c,
    std::string_view name) {
    if (name == k_fps) {
        return
            static_cast<double>(
                c.fps);
    }
    if (name == k_space) {
        return
            static_cast<double>(
                c.spaceSize);
    }
    if (name == k_count) {
        return
            static_cast<double>(
                c.count);
    }
    if (name == k_speed) {
        return
            c.maxSpeed;
    }
    if (name == k_accel) {
        return
            c.maxAcceleration;
    }
    if (name == k_sight) {
        return
            c.sightRange;
    }
    if (name == k_sep) {
        return
            c.separationRange;
    }
    return 0.0;
}

inline double eval_real(
    const Config& c,
    std::string_view end) {
    double number = 0.0;
    if (literal(
            end,
            number)) {
        return number;
    }
    if (end == n_half) {
        return
            static_cast<double>(
                c.spaceSize
                /
                2);
    }
    return
        field_value(
            c,
            end);
}

inline long long eval(
    const Config& c,
    std::string_view end) {
    return
        static_cast<long long>(
            eval_real(
                c,
                end));
}

// Closed integer interval, one unsigned comparison.
inline bool inside(
    long long v,
    long long lo,
    long long hi) {
    const unsigned long long d =
        static_cast<unsigned long long>(
            v
            -
            lo);
    const unsigned long long w =
        static_cast<unsigned long long>(
            hi
            -
            lo);
    return
        d <= w;
}

inline bool open_lo(
    double v,
    double lo,
    double hi) {
    return
        v > lo
        &&
        v <= hi;
}

inline bool closed(
    double v,
    double lo,
    double hi) {
    return
        v >= lo
        &&
        v <= hi;
}

inline std::string weight_text(
    std::string_view name) {
    std::string text;
    text.reserve(
        name.size()
        +
        32);
    text.append(
        name);
    text.append(
        " ");
    text.append(
        m_weight);
    return text;
}

// The only append site.
struct Sink {
    std::vector<Issue>& out;

    void operator()(
        bool ok,
        std::string_view field,
        std::string_view msg) const {
        if (ok) {
            return;
        }
        out.push_back(
            Issue{
                field,
                std::string(
                    msg),
            });
    }
};

inline thread_local const Config* g_cfg =
    nullptr;

inline void row_fps(
    const Sink& sink) {
    const Config& c =
        *g_cfg;
    const Row& row =
        rows[0];
    const long long lo =
        eval(
            c,
            row.iv.lo);
    const long long hi =
        eval(
            c,
            row.iv.hi);
    const bool ok =
        inside(
            c.fps,
            lo,
            hi);
    sink(
        ok,
        row.field,
        row.msg);
}

inline void row_space(
    const Sink& sink) {
    const Config& c =
        *g_cfg;
    const Row& row =
        rows[1];
    const long long lo =
        eval(
            c,
            row.iv.lo);
    const long long hi =
        eval(
            c,
            row.iv.hi);
    const bool ok =
        inside(
            c.spaceSize,
            lo,
            hi);
    sink(
        ok,
        row.field,
        row.msg);
}

inline void row_count(
    const Sink& sink) {
    const Config& c =
        *g_cfg;
    const Row& row =
        rows[2];
    const long long lo =
        eval(
            c,
            row.iv.lo);
    const long long hi =
        eval(
            c,
            row.iv.hi);
    const bool ok =
        inside(
            c.count,
            lo,
            hi);
    sink(
        ok,
        row.field,
        row.msg);
}

inline void row_speed(
    const Sink& sink) {
    const Config& c =
        *g_cfg;
    const Row& row =
        rows[3];
    const double lo =
        eval_real(
            c,
            row.iv.lo);
    const double hi =
        eval_real(
            c,
            row.iv.hi);
    const bool ok =
        open_lo(
            c.maxSpeed,
            lo,
            hi);
    sink(
        ok,
        row.field,
        row.msg);
}

inline void row_accel(
    const Sink& sink) {
    const Config& c =
        *g_cfg;
    const Row& row =
        rows[4];
    const double lo =
        eval_real(
            c,
            row.iv.lo);
    const double hi =
        eval_real(
            c,
            row.iv.hi);
    const bool ok =
        open_lo(
            c.maxAcceleration,
            lo,
            hi);
    sink(
        ok,
        row.field,
        row.msg);
}

inline void row_sight(
    const Sink& sink) {
    const Config& c =
        *g_cfg;
    const Row& row =
        rows[5];
    const double lo =
        eval_real(
            c,
            row.iv.lo);
    const double hi =
        eval_real(
            c,
            row.iv.hi);
    const bool ok =
        open_lo(
            c.sightRange,
            lo,
            hi);
    sink(
        ok,
        row.field,
        row.msg);
}

inline void row_sep(
    const Sink& sink) {
    const Config& c =
        *g_cfg;
    const Row& row =
        rows[6];
    const double lo =
        eval_real(
            c,
            row.iv.lo);
    const double hi =
        eval_real(
            c,
            row.iv.hi);
    const bool ok =
        open_lo(
            c.separationRange,
            lo,
            hi);
    sink(
        ok,
        row.field,
        row.msg);
}

inline void row_weight(
    const Sink& sink) {
    const Config& c =
        *g_cfg;
    const Row& row =
        rows[7];
    const double lo =
        eval_real(
            c,
            row.iv.lo);
    const double hi =
        eval_real(
            c,
            row.iv.hi);
    for (const auto& kv :
         c.ruleWeights) {
        const bool ok =
            closed(
                kv.second,
                lo,
                hi);
        const std::string text =
            weight_text(
                kv.first);
        sink(
            ok,
            kv.first,
            text);
    }
}

// Shared by the serial and the parallel index ranges.
inline void stage(
    const Sink& sink,
    int from,
    int to) {
    for (int i = from;
         i < to;
         ++i) {
        switch (i) {
        case 0:
            row_fps(
                sink);
            break;
        case 1:
            row_space(
                sink);
            break;
        case 2:
            row_count(
                sink);
            break;
        case 3:
            row_speed(
                sink);
            break;
        case 4:
            row_accel(
                sink);
            break;
        case 5:
            row_sight(
                sink);
            break;
        case 6:
            row_sep(
                sink);
            break;
        case 7:
            row_weight(
                sink);
            break;
        }
    }
}

inline std::thread spawn(
    const Config& c,
    std::vector<Issue>& box,
    int from,
    int to) {
    return std::thread(
        [&c, &box, from, to] {
            g_cfg = &c;
            stage(
                Sink{box},
                from,
                to);
        });
}

inline void splice(
    std::vector<Issue>& out,
    const std::vector<Issue>& box) {
    out.insert(
        out.end(),
        box.begin(),
        box.end());
}

inline void validate(
    const Config& c,
    std::vector<Issue>& out) {
    std::vector<Issue> box_a;
    std::vector<Issue> box_3;
    std::vector<Issue> box_4;
    std::vector<Issue> box_5;

    g_cfg = &c;

    stage(
        Sink{box_a},
        0,
        2);

    std::thread t3 =
        spawn(
            c,
            box_3,
            2,
            4);

    std::thread t4 =
        spawn(
            c,
            box_4,
            4,
            6);

    t3.join();
    t4.join();

    g_cfg = &c;

    stage(
        Sink{box_5},
        6,
        8);

    splice(
        out,
        box_a);
    splice(
        out,
        box_3);
    splice(
        out,
        box_4);
    splice(
        out,
        box_5);
}

static_assert(
    count_rows == 8,
    "seven scalar rows plus one each-row");

} // namespace sim
