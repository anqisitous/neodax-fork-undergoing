#include "viewer_core.hpp"
#include <sstream>
#include <algorithm>

namespace nx {

void Layout::compute() {
    const int pad = 20;
    const int barH = 40;
    const int gap = 8;
    const int rightW = 380;
    const int guideH = 170;
    const int bottom = pad + barH + gap;
    const int top = window.h - 30; /* status line */
    bar = Rect{pad, pad, window.w - pad*2, barH};
    if (codeVisible) {
        int codeH = 230;
        int mainH = top - bottom - codeH - gap;
        if (mainH < 120) mainH = 120;
        graph = Rect{pad, bottom + codeH + gap, window.w - pad*3 - rightW, mainH};
        guide = Rect{window.w - pad - rightW, bottom + codeH + gap + mainH - guideH, rightW, guideH};
        list  = Rect{window.w - pad - rightW, bottom + codeH + gap, rightW, mainH - guideH - gap};
        code  = Rect{pad, bottom, window.w - pad*2, codeH};
    } else {
        int mainH = top - bottom;
        graph = Rect{pad, bottom, window.w - pad*3 - rightW, mainH};
        guide = Rect{window.w - pad - rightW, bottom + mainH - guideH, rightW, guideH};
        list  = Rect{window.w - pad - rightW, bottom, rightW, mainH - guideH - gap};
        code  = Rect{pad, bottom, 0, 0};
    }
}

const FuncInfo* ViewModel::selectedFunc() const {
    if (sel.func < 0 || sel.func >= (int)fns.size()) return nullptr;
    return &fns[sel.func];
}

void ViewModel::setSelection(int role, int ring, int func) {
    sel.role = role; sel.ring = ring; sel.func = func;
    rebuildRows();
    rebuildCode();
    rebuildGuide();
}

void ViewModel::rebuildRows() {
    rows.clear();
    const FuncInfo* f = selectedFunc();
    if (f) {
        rows.push_back({"[function]", f->name, f->addr, sel.func});
        rows.push_back({"role", f->role, "ring=" + std::to_string(f->ring), -1});
        rows.push_back({"args/ret", "nargs=" + std::to_string(f->nargs), "ret=" + f->ret, -1});
        rows.push_back({"[parents]", "", "", -1});
        /* parent/child rows are filled by shim which knows edges; keep placeholders */
        rows.push_back({"[children]", "", "", -1});
    } else {
        rows.push_back({"[map]", "no selection", "pick role/ring/function", -1});
        rows.push_back({"hint", "Tab/Shift+Tab/Q", "keyboard navigation", -1});
    }
}

static std::string extractFuncCode(const std::string& all, const std::string& addr) {
    if (all.empty() || addr.empty()) return "";
    std::string needle = "[" + addr + "]";
    size_t pos = all.find(needle);
    if (pos == std::string::npos) return "";
    size_t lineStart = all.rfind('\n', pos);
    lineStart = (lineStart == std::string::npos) ? 0 : lineStart + 1;
    size_t end = all.find("\n}\n", pos);
    if (end == std::string::npos) end = all.size(); else end = end + 2;
    return all.substr(lineStart, end - lineStart);
}

void ViewModel::rebuildCode() {
    const FuncInfo* f = selectedFunc();
    if (!f) { codeText.clear(); return; }
    std::string c = extractFuncCode(workflowAll, f->addr);
    if (c.empty()) c = "(no recovered code)";
    if (view == ViewMode::Code) codeText = c;
    else if (view == ViewMode::Asm) codeText = f->asmText.empty() ? "(no assembly)" : f->asmText;
    else codeText = "// ---- recovered code ----\n" + c + "\n\n// ---- assembly ----\n" + (f->asmText.empty()?"(no assembly)":f->asmText);
}

std::string CodeAdvisor::render(AppMode mode, ViewMode view, const Selection& sel,
                                const std::vector<FuncInfo>& fns, int edges, bool codeVisible) const {
    std::ostringstream o;
    o << "[Code Advisor / 非LLM]\n";
    o << "目的: コードを楽に読む地図。判断は実コードで確認。\n\n";
    if (mode == AppMode::Replay) {
        o << "MODE: Replay\n- state JSON/leveldb を読みタブ配置を再現\n- stuck tab を確認\n- 次: state path を入力\n";
        return o.str();
    }
    o << "MODE: Analyze  view=" << (view==ViewMode::Code?"Code":view==ViewMode::Asm?"Asm":"Both") << "\n";
    if (fns.empty()) {
        o << "- 次: バイナリ/.app を開いて Analyze\n- 読み順: role -> ring -> function -> code\n";
        return o.str();
    }
    o << "- functions=" << fns.size() << " edges=" << edges << "\n";
    if (sel.func >= 0 && sel.func < (int)fns.size()) {
        const auto& f = fns[sel.func];
        o << "- 選択: " << f.name << " " << f.addr << "\n";
        o << "  role=" << f.role << " ring=" << f.ring << " nargs=" << f.nargs << " ret=" << f.ret << "\n";
        o << "  parents=" << f.parents << " children=" << f.children << "\n";
        o << "- 次: " << (codeVisible ? "code/asm を読み、親->自分->子で追う" : "ノードをクリックして code を開く") << "\n";
        if (f.children == 0 && f.parents > 0) o << "- パターン: leaf。入力/戻り値を先に確認。\n";
        else if (f.children > 3) o << "- パターン: hub。子を小さく分けて読む。\n";
        else o << "- パターン: 中間。局所的に読む。\n";
    } else if (sel.role >= 0) {
        o << "- 選択: role index=" << sel.role << " ring=" << sel.ring << "\n- 次: ring/関数へ降りる\n";
    } else {
        o << "- 次: 左グラフで role を選ぶ (Tab/Shift+Tab/Q)\n";
    }
    o << "\n※ 参考構造。実コードを読んで確認。";
    return o.str();
}

void ViewModel::rebuildGuide() {
    CodeAdvisor adv;
    guideText = adv.render(mode, view, sel, fns, totalEdges, codeVisible);
}

} // namespace nx
