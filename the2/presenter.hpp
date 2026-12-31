#ifndef THE2_PRESENTER_HPP
#define THE2_PRESENTER_HPP

#include <string>
#include <vector>

/*
 * Presentation boundary for existing-code review tools.
 *
 * This module accepts an already-built model and returns display-ready data.
 * It does not parse specs, choose a workflow, run circuit gates, render HTML,
 * or write files. A future viewer can consume Screen without owning analysis.
 */
namespace the2_presenter {

enum class Area {
    strategy,
    presenter,
    model,
    ux_design,
    viewer,
    output,
    debug,
    other
};

struct Node {
    std::string id;
    std::string label;
    Area area = Area::other;
};

struct Edge {
    std::string from;
    std::string kind;
    std::string to;
};

struct Model {
    std::string title;
    std::string selected_strategy;
    std::vector<Node> nodes;
    std::vector<Edge> edges;
    std::vector<std::string> findings;
};

struct Section {
    Area area = Area::other;
    std::string title;
    std::vector<Node> nodes;
};

struct Screen {
    std::string title;
    std::string selected_strategy;
    std::string summary;
    std::vector<Section> sections;
    std::vector<Edge> edges;
    std::vector<std::string> findings;
};

/* Pure projection: preserves input node/edge/finding order and changes no data. */
Screen present(const Model &model);

}  // namespace the2_presenter

#endif
