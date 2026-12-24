#pragma once
/* viewer_core.hpp — pure C++ low-level viewer core (no Cocoa/AppKit).
 * Angular/blocky layout + deterministic code advisor.
 * The .mm shim handles window/messaging only and delegates here.
 */
#include <string>
#include <vector>

namespace nx {

struct Rect { int x=0,y=0,w=0,h=0; bool contains(int px,int py) const { return px>=x&&px<x+w&&py>=y&&py<y+h; } };
struct Color { float r=0,g=0,b=0,a=1; };

enum class ViewMode { Code=0, Asm=1, Both=2 };
enum class AppMode  { Analyze=0, Replay=1 };

struct FuncInfo {
    std::string name;
    std::string role;
    std::string addr;
    std::string ret;
    std::string asmText;
    int roleIdx = 0;
    int ring = -1;
    int nargs = 0;
    int parents = 0;
    int children = 0;
};

struct Selection {
    int func = -1;
    int role = -1;
    int ring = -1;
};

class Layout {
public:
    Rect window{0,0,1200,780};
    Rect graph, guide, list, code, bar;
    bool codeVisible = false;
    void compute();
};

class CodeAdvisor {
public:
    std::string render(AppMode mode, ViewMode view, const Selection& sel,
                       const std::vector<FuncInfo>& fns, int edges, bool codeVisible) const;
};

struct ListRow { std::string kind, name, info; int funcIndex = -1; };

class ViewModel {
public:
    AppMode mode = AppMode::Analyze;
    ViewMode view = ViewMode::Code;
    Selection sel;
    std::vector<FuncInfo> fns;
    std::vector<ListRow> rows;
    std::string status = "Vibe Code Advisor (non-LLM): open a binary, pick a node, read code.";
    std::string path;
    std::string workflowAll;
    std::string codeText;
    std::string guideText;
    int totalEdges = 0;
    bool codeVisible = false;

    void setSelection(int role, int ring, int func);
    void rebuildRows();
    void rebuildGuide();
    void rebuildCode();
    const FuncInfo* selectedFunc() const;
};

} // namespace nx
