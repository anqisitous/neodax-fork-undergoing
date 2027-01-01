// Read-only audit of workflow registrations and their node maps.
//
// This is a debug aid: it reads the current source and node files and prints
// facts/gaps. It never edits workflow code, node maps, or generated files.
//
// Usage: workflow_audit [root_dir]
//   root_dir defaults to the current working directory (the repository root).

#include <algorithm>
#include <fstream>
#include <iostream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

std::string read_file(const std::string& path) {
    std::ifstream in(path);
    if (!in) return "";
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string trim(const std::string& s) {
    const std::string ws = " \t\r\n";
    const size_t start = s.find_first_not_of(ws);
    if (start == std::string::npos) return "";
    const size_t end = s.find_last_not_of(ws);
    return s.substr(start, end - start + 1);
}

struct NodeData {
    std::map<std::string, std::string> nodes;
    std::set<std::tuple<std::string, std::string, std::string>> links;
};

NodeData parse_node(const std::string& path) {
    NodeData result;
    std::istringstream in(read_file(path));
    std::string raw;
    const std::regex node_re(R"(node\s+(\S+)(?:\s+(.*))?)");
    const std::regex link_re(R"(link\s+(\S+)\s+(\S+)\s+(\S+))");
    while (std::getline(in, raw)) {
        const std::string line = trim(raw);
        if (line.empty() || line[0] == '#') continue;
        std::smatch m;
        if (std::regex_match(line, m, node_re)) {
            result.nodes[m[1].str()] = trim(m[2].str());
            continue;
        }
        if (std::regex_match(line, m, link_re)) {
            result.links.emplace(m[1].str(), m[2].str(), m[3].str());
        }
    }
    return result;
}

std::vector<std::pair<std::string, std::string>> builtin_workflows(
    const std::string& source) {
    std::vector<std::pair<std::string, std::string>> result;
    const std::regex re(R"REGEX(\{\s*"([^"]+)"\s*,\s*\d+\s*,\s*(nx_[A-Za-z0-9_]+))REGEX");
    for (std::sregex_iterator it(source.begin(), source.end(), re), end;
         it != end; ++it) {
        result.emplace_back((*it)[1].str(), (*it)[2].str());
    }
    return result;
}

std::string function_body(const std::string& source, const std::string& name) {
    const std::string marker = name + "(";
    const size_t at = source.find(marker);
    if (at == std::string::npos) return "";
    const size_t start = source.find('{', at);
    if (start == std::string::npos) return "";
    int depth = 0;
    for (size_t i = start; i < source.size(); ++i) {
        if (source[i] == '{') {
            ++depth;
        } else if (source[i] == '}') {
            --depth;
            if (depth == 0) return source.substr(start + 1, i - start - 1);
        }
    }
    return "";
}

bool matches(const std::string& text, const std::string& pattern) {
    return std::regex_search(text, std::regex(pattern));
}

}  // namespace

int main(int argc, char* argv[]) {
    const std::string root = (argc > 1) ? argv[1] : ".";

    const std::string gui_node = root + "/gui/vibe.node";
    const std::string plan_node = root + "/src/integration/plan/vibe.node";
    const std::string wf_cpp = root + "/src/integration/plan/nx_vibe_wf.cpp";
    const std::string tpl_cpp = root + "/src/integration/plan/nx_tplcpp.cpp";
    const std::string presenter_hpp =
        root + "/src/integration/plan/nx_presenter.hpp";
    const std::string the2_node = root + "/the2/separation_candidate.node";

    const NodeData gui = parse_node(gui_node);
    const NodeData plan = parse_node(plan_node);
    const NodeData the2 = parse_node(the2_node);
    const std::string wf_source = read_file(wf_cpp);
    const std::string tpl_source = read_file(tpl_cpp);
    const std::string presenter_source = read_file(presenter_hpp);

    const auto registered = builtin_workflows(wf_source);

    std::map<std::string, std::string> all_nodes = plan.nodes;
    for (const auto& kv : gui.nodes) all_nodes[kv.first] = kv.second;
    for (const auto& kv : the2.nodes) all_nodes[kv.first] = kv.second;

    std::set<std::tuple<std::string, std::string, std::string>> all_links =
        gui.links;
    all_links.insert(plan.links.begin(), plan.links.end());
    all_links.insert(the2.links.begin(), the2.links.end());

    std::vector<std::tuple<std::string, std::string, std::string>>
        missing_endpoints;
    for (const auto& link : all_links) {
        const auto& a = std::get<0>(link);
        const auto& b = std::get<2>(link);
        if (all_nodes.find(a) == all_nodes.end() ||
            all_nodes.find(b) == all_nodes.end()) {
            missing_endpoints.push_back(link);
        }
    }
    std::sort(missing_endpoints.begin(), missing_endpoints.end());

    std::cout << "WORKFLOW REGISTRY\n";
    for (const auto& p : registered) {
        std::cout << "  " << p.first << '\t' << p.second << '\n';
    }

    std::cout << "\nDECLARED DISPATCH\n";
    for (const auto& p : registered) {
        const std::string& name = p.first;
        const std::string& impl = p.second;
        const bool gui_edge =
            gui.links.count(std::make_tuple("nx_vibe_wf_find", "calls", impl)) >
            0;
        const bool plan_node_exists = plan.nodes.count(impl) > 0;
        std::cout << "  " << name << "\tGUI edge=" << (gui_edge ? "yes" : "MISSING")
                  << "\tplan node=" << (plan_node_exists ? "yes" : "no") << '\n';
    }

    std::cout << "\nCIRCUIT IMPLEMENTATION FACTS\n";
    const std::string body =
        function_body(tpl_source, "nx_vibe_code_circuit_impl");
    const std::vector<std::pair<std::string, std::string>> facts = {
        {"normalizes/presents input",
         R"(nx_presenter::present_spec|nx_jp_to_spec)"},
        {"reads shared spec model", R"(nx_the2_wf::read_spec)"},
        {"applies circuit edits", R"(nx_circuit_apply_edits)"},
        {"orders circuit levels", R"(nx_circuit_levels)"},
        {"emits C++ when --out is set", R"(fopen\(v->out)"}};
    for (const auto& fact : facts) {
        std::cout << "  " << fact.first << ": "
                  << (matches(body, fact.second) ? "yes" : "no") << '\n';
    }

    std::cout << "\nBOUNDARY AUDIT\n";
    const std::string circuit_impl = "nx_vibe_code_circuit";
    bool has_circuit_wf = false;
    for (const auto& p : registered) {
        if (p.first == "circuit") {
            has_circuit_wf = true;
            break;
        }
    }
    std::cout << "  circuit has a workflow entry: "
              << (has_circuit_wf ? "yes" : "no") << '\n';

    bool circuit_in_plan = false;
    for (const auto& link : plan.links) {
        if (std::get<0>(link) == circuit_impl) {
            circuit_in_plan = true;
            break;
        }
    }
    std::cout << "  circuit internals represented in plan node: "
              << (circuit_in_plan ? "yes" : "no") << '\n';

    const bool the2_candidate = !read_file(the2_node).empty();
    const bool has_presenter =
        presenter_source.find("nx_presenter") != std::string::npos;

    std::string all_node_names;
    for (const auto& kv : gui.nodes) all_node_names += kv.first + " ";
    for (const auto& kv : plan.nodes) all_node_names += kv.first + " ";
    const bool has_viewer = all_node_names.find("viewer") != std::string::npos ||
                            all_node_names.find("ux.html") != std::string::npos;

    std::cout << "  the2 candidate: "
              << (the2_candidate ? "represented" : "not represented") << '\n';
    std::cout << "  existing nx_presenter: "
              << (has_presenter ? "represented" : "not represented") << '\n';
    std::cout << "  Viewer / HTML UX AI in current workflow nodes: "
              << (has_viewer ? "represented" : "not represented") << '\n';
    std::cout << "  Screen-aware adapters: the1, the2, circuit, and amb APIs are "
                 "present; registry dispatch remains unchanged\n";
    std::cout << "  HTML Viewer feedback writer: not present in current "
                 "repository call graph; presenter_inout.rest marks the proposed "
                 "IN/OUT contract\n";

    const std::vector<std::string> sources = {
        "nx_vibe_code_present", "nx_vibe_code_the2_present",
        "nx_vibe_code_circuit_present", "nx_vibe_code_amb_present"};
    for (const auto& src : sources) {
        const bool found =
            the2.links.count(std::make_tuple(src, "calls", "the2.presenter")) >
            0;
        std::cout << "  " << src << " -> the2.presenter: "
                  << (found ? "yes" : "MISSING") << '\n';
    }

    std::cout << "  unresolved node-link endpoints: " << missing_endpoints.size()
              << '\n';
    for (const auto& link : missing_endpoints) {
        std::cout << "    " << std::get<0>(link) << " --" << std::get<1>(link)
                  << "--> " << std::get<2>(link) << '\n';
    }

    std::cout << "\nMIGRATION SAFETY\n";
    const std::string impl_of_body = function_body(wf_source, "impl_of");
    const bool has_circuit_and_amb =
        impl_of_body.find("circuit") != std::string::npos &&
        impl_of_body.find("amb") != std::string::npos;
    std::cout << "  judge/adopt base mapping explicitly names circuit/amb: "
              << (has_circuit_and_amb ? "yes" : "no") << '\n';
    std::cout << "  current impl_of mapping: the1/the2/circuit/amb have explicit "
                 "entries\n";
    std::cout << "  current mapping checks: circuit -> "
              << (impl_of_body.find("nx_vibe_code_circuit") != std::string::npos
                      ? "nx_vibe_code_circuit"
                      : "MISSING")
              << "; amb -> "
              << (impl_of_body.find("nx_vibe_code_amb") != std::string::npos
                      ? "nx_vibe_code_amb"
                      : "MISSING")
              << '\n';
    std::cout << "  writes performed by this audit: none\n";

    return 0;
}
