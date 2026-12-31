#include "presenter.hpp"

#include <array>
#include <sstream>

namespace the2_presenter {
namespace {

struct AreaName {
    Area area;
    const char *title;
};

constexpr std::array<AreaName, 8> kAreas = {{
    {Area::strategy, "分析方式"},
    {Area::presenter, "入力の整形"},
    {Area::model, "意味モデル"},
    {Area::ux_design, "HTML UX デザイン AI"},
    {Area::viewer, "表示"},
    {Area::output, "生成・出力"},
    {Area::debug, "デバッグ"},
    {Area::other, "その他"},
}};

}  // namespace

Screen present(const Model &model) {
    Screen screen;
    screen.title = model.title;
    screen.selected_strategy = model.selected_strategy;
    screen.edges = model.edges;
    screen.findings = model.findings;

    std::ostringstream summary;
    summary << "ノード " << model.nodes.size()
            << " / 接続 " << model.edges.size()
            << " / 指摘 " << model.findings.size();
    screen.summary = summary.str();

    for (const AreaName &entry : kAreas) {
        Section section;
        section.area = entry.area;
        section.title = entry.title;
        for (const Node &node : model.nodes)
            if (node.area == entry.area) section.nodes.push_back(node);
        if (!section.nodes.empty()) screen.sections.push_back(section);
    }
    return screen;
}

}  // namespace the2_presenter
