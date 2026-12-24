/*
 * code_advisor.c — vibe code advisor (non-LLM) low-level C "class" implementation.
 *
 * Constraints (per request):
 *   - Pure C only (.c). No Objective-C, no C++, no .mm.
 *   - "Classes" are implemented low-level as structs + vtables (function pointers).
 *   - Messaging/dispatch is delegated to the class vtable (not ObjC messaging).
 *   - Other files are not modified; this module can be delegated to by gui code.
 *
 * Purpose: make reading/fixing code easy for vibe coders by giving a deterministic
 * map (selection -> next action) instead of an LLM conversation.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef NX_MAX_NAME
#define NX_MAX_NAME 128
#endif

/* ---- low-level base "class" ---- */
typedef struct NxObject NxObject;
typedef struct NxVTable {
    const char *name;
    void (*destroy)(NxObject *self);
} NxVTable;

struct NxObject {
    const NxVTable *vt; /* class pointer */
};

static void nx_object_destroy(NxObject *self) {
    if (!self) return;
    if (self->vt && self->vt->destroy) self->vt->destroy(self);
    else free(self);
}

/* ---- Layout "class" (GUI zones) ---- */
typedef struct NxRect { int x, y, w, h; } NxRect;

typedef struct NxLayout {
    NxObject base;
    NxRect window;
    NxRect graph;      /* left: structure/map */
    NxRect guide;      /* right-top: advisor */
    NxRect inspector;  /* right-mid: list/table */
    NxRect code;       /* bottom: recovered code/asm */
    NxRect toolbar;    /* bottom bar */
    int code_visible;
} NxLayout;

static void nx_layout_destroy(NxObject *self) { free(self); }
static const NxVTable NX_LAYOUT_VT = { "NxLayout", nx_layout_destroy };

static void nx_layout_compute(NxLayout *self) {
    /* Extend old way: graph left, advisor+inspector right, code bottom. */
    int W = self->window.w;
    int H = self->window.h;
    int pad = 20;
    int bar_h = 44;
    int top = H - 32;
    int bottom = pad + bar_h;
    int right_w = 376;
    int guide_h = 176;
    int gap = 8;

    self->toolbar = (NxRect){ pad, 18, W - pad * 2, 34 };
    if (self->code_visible) {
        int code_h = 228;
        int main_h = top - bottom - code_h - gap;
        if (main_h < 120) main_h = 120;
        self->graph     = (NxRect){ pad, bottom + code_h + gap, W - pad*3 - right_w, main_h };
        self->guide     = (NxRect){ W - pad - right_w, bottom + code_h + gap + (main_h - guide_h), right_w, guide_h };
        self->inspector = (NxRect){ W - pad - right_w, bottom + code_h + gap, right_w, main_h - guide_h - gap };
        self->code      = (NxRect){ pad, bottom, W - pad*2, code_h };
    } else {
        int main_h = top - bottom;
        self->graph     = (NxRect){ pad, bottom, W - pad*3 - right_w, main_h };
        self->guide     = (NxRect){ W - pad - right_w, bottom + (main_h - guide_h), right_w, guide_h };
        self->inspector = (NxRect){ W - pad - right_w, bottom, right_w, main_h - guide_h - gap };
        self->code      = (NxRect){ pad, bottom, W - pad*2, 0 };
    }
}

static NxLayout *nx_layout_new(int w, int h) {
    NxLayout *self = (NxLayout *)calloc(1, sizeof(NxLayout));
    if (!self) return NULL;
    self->base.vt = &NX_LAYOUT_VT;
    self->window = (NxRect){ 0, 0, w, h };
    self->code_visible = 0;
    nx_layout_compute(self);
    return self;
}

/* ---- Selection / state model ---- */
typedef enum NxViewMode {
    NX_VIEW_CODE = 0,
    NX_VIEW_ASM = 1,
    NX_VIEW_BOTH = 2
} NxViewMode;

typedef enum NxAppMode {
    NX_MODE_ANALYZE = 0,
    NX_MODE_REPLAY  = 1
} NxAppMode;

typedef struct NxSelection {
    int func_idx;
    int role_idx;
    int ring_idx;
    char func_name[NX_MAX_NAME];
    char role_name[NX_MAX_NAME];
    char address[NX_MAX_NAME];
    char ret_origin[NX_MAX_NAME];
    int nargs;
    int parents;
    int children;
} NxSelection;

typedef struct NxStats {
    int functions;
    int edges;
    int rings;
} NxStats;

/* ---- CodeAdvisor "class" ---- */
typedef struct NxCodeAdvisor NxCodeAdvisor;
typedef struct NxCodeAdvisorVTable {
    NxVTable base;
    void (*set_mode)(NxCodeAdvisor *self, NxAppMode mode);
    void (*set_view)(NxCodeAdvisor *self, NxViewMode view);
    void (*set_stats)(NxCodeAdvisor *self, NxStats stats);
    void (*set_selection)(NxCodeAdvisor *self, const NxSelection *sel);
    int  (*render_guide)(const NxCodeAdvisor *self, char *out, size_t cap);
} NxCodeAdvisorVTable;

struct NxCodeAdvisor {
    const NxCodeAdvisorVTable *vt;
    NxAppMode mode;
    NxViewMode view;
    NxStats stats;
    NxSelection sel;
    int code_visible;
};

static void nx_advisor_destroy(NxObject *self) { free(self); }

static void nx_advisor_set_mode(NxCodeAdvisor *self, NxAppMode mode) { self->mode = mode; }
static void nx_advisor_set_view(NxCodeAdvisor *self, NxViewMode view) { self->view = view; }
static void nx_advisor_set_stats(NxCodeAdvisor *self, NxStats stats) { self->stats = stats; }
static void nx_advisor_set_selection(NxCodeAdvisor *self, const NxSelection *sel) {
    if (sel) self->sel = *sel;
}

static const char *nx_view_name(NxViewMode v) {
    switch (v) {
        case NX_VIEW_CODE: return "Code";
        case NX_VIEW_ASM:  return "Asm";
        case NX_VIEW_BOTH: return "Both";
        default: return "Code";
    }
}

static int nx_advisor_render_guide(const NxCodeAdvisor *self, char *out, size_t cap) {
    int n = 0;
    if (!out || cap == 0) return 0;
    out[0] = '\0';
    n += snprintf(out + n, cap - (size_t)n,
        "[Code Advisor / 非LLM]\n"
        "目的: コードを楽に読むための地図。判断は実コードで確認。\n\n");
    if (n < 0) return 0;

    if (self->mode == NX_MODE_REPLAY) {
        n += snprintf(out + n, cap - (size_t)n,
            "MODE: Replay (DeepAI workspace-tabs)\n"
            "- state JSON/leveldb を読み、タブ配置を再現\n"
            "- stuck tab = 所有スレッド不一致で閉じられない候補\n"
            "- 次: state path を入力して Replay を実行\n"
            "- 出力: repaired/fixed JSON は別処理 (nx_deepai_fix_*)\n");
        return n;
    }

    n += snprintf(out + n, cap - (size_t)n, "MODE: Analyze  view=%s\n", nx_view_name(self->view));
    if (self->stats.functions <= 0) {
        n += snprintf(out + n, cap - (size_t)n,
            "- 次: バイナリ/.app を開いて Analyze\n"
            "- 読み順: role -> ring -> function -> code\n"
            "- 親=呼び出し元 / 子=影響先\n");
        return n;
    }

    n += snprintf(out + n, cap - (size_t)n,
        "- functions=%d edges=%d rings=%d\n",
        self->stats.functions, self->stats.edges, self->stats.rings);

    if (self->sel.func_idx >= 0) {
        n += snprintf(out + n, cap - (size_t)n,
            "- 選択: %s  %s\n"
            "  role=%s ring=%d nargs=%d ret=%s\n"
            "  parents=%d children=%d\n",
            self->sel.func_name, self->sel.address,
            self->sel.role_name, self->sel.ring_idx, self->sel.nargs, self->sel.ret_origin,
            self->sel.parents, self->sel.children);
        n += snprintf(out + n, cap - (size_t)n, "- 次: %s\n",
            self->code_visible ? "recovered code/asm を読み、親->自分->子で追う"
                               : "ノードをクリックして code を開く");
        if (self->sel.children == 0 && self->sel.parents > 0)
            n += snprintf(out + n, cap - (size_t)n, "- パターン: leaf(末端)。入力/戻り値を先に確認。\n");
        else if (self->sel.children > 3)
            n += snprintf(out + n, cap - (size_t)n, "- パターン: hub(分岐)。子を小さく分けて読む。\n");
        else
            n += snprintf(out + n, cap - (size_t)n, "- パターン: 中間ノード。局所的に読む。\n");
    } else if (self->sel.role_idx >= 0) {
        n += snprintf(out + n, cap - (size_t)n,
            "- 選択: role=%s ring=%d\n- 次: ring/関数へ降りる\n",
            self->sel.role_name, self->sel.ring_idx);
    } else {
        n += snprintf(out + n, cap - (size_t)n,
            "- 次: 左グラフで role を選ぶ (Tab/Shift+Tab/Q)\n");
    }
    n += snprintf(out + n, cap - (size_t)n, "\n※ 参考構造。実コードを読んで確認。\n");
    return n;
}

static const NxCodeAdvisorVTable NX_ADVISOR_VT = {
    { "NxCodeAdvisor", nx_advisor_destroy },
    nx_advisor_set_mode,
    nx_advisor_set_view,
    nx_advisor_set_stats,
    nx_advisor_set_selection,
    nx_advisor_render_guide
};

static NxCodeAdvisor *nx_code_advisor_new(void) {
    NxCodeAdvisor *self = (NxCodeAdvisor *)calloc(1, sizeof(NxCodeAdvisor));
    if (!self) return NULL;
    self->vt = &NX_ADVISOR_VT;
    self->mode = NX_MODE_ANALYZE;
    self->view = NX_VIEW_CODE;
    self->sel.func_idx = -1;
    self->sel.role_idx = -1;
    self->sel.ring_idx = -1;
    snprintf(self->sel.role_name, sizeof(self->sel.role_name), "%s", "(none)");
    snprintf(self->sel.ret_origin, sizeof(self->sel.ret_origin), "%s", "?");
    return self;
}

/* ---- minimal "message" dispatch helpers (C function calls, not ObjC) ---- */
void nx_adv_set_mode(NxCodeAdvisor *a, NxAppMode m) { a->vt->set_mode(a, m); }
void nx_adv_set_view(NxCodeAdvisor *a, NxViewMode v) { a->vt->set_view(a, v); }
void nx_adv_set_stats(NxCodeAdvisor *a, NxStats s) { a->vt->set_stats(a, s); }
void nx_adv_set_selection(NxCodeAdvisor *a, const NxSelection *s) { a->vt->set_selection(a, s); }
int  nx_adv_render(const NxCodeAdvisor *a, char *out, size_t cap) { return a->vt->render_guide(a, out, cap); }

/* ---- demo / manual verification (no side effects unless run) ---- */
#ifdef CODE_ADVISOR_DEMO
int main(void) {
    NxLayout *layout = nx_layout_new(1200, 780);
    layout->code_visible = 1;
    nx_layout_compute(layout);
    printf("layout graph=(%d,%d,%d,%d) guide=(%d,%d,%d,%d) code=(%d,%d,%d,%d)\n",
        layout->graph.x, layout->graph.y, layout->graph.w, layout->graph.h,
        layout->guide.x, layout->guide.y, layout->guide.w, layout->guide.h,
        layout->code.x, layout->code.y, layout->code.w, layout->code.h);

    NxCodeAdvisor *adv = nx_code_advisor_new();
    NxStats st = { 120, 340, 5 };
    nx_adv_set_stats(adv, st);
    adv->code_visible = 1;
    NxSelection sel;
    memset(&sel, 0, sizeof(sel));
    sel.func_idx = 7; sel.role_idx = 2; sel.ring_idx = 1; sel.nargs = 2; sel.parents = 3; sel.children = 1;
    snprintf(sel.func_name, sizeof(sel.func_name), "%s", "parse_header");
    snprintf(sel.role_name, sizeof(sel.role_name), "%s", "parser");
    snprintf(sel.address, sizeof(sel.address), "%s", "0x10001234");
    snprintf(sel.ret_origin, sizeof(sel.ret_origin), "%s", "computed");
    nx_adv_set_selection(adv, &sel);

    char buf[1024];
    nx_adv_render(adv, buf, sizeof(buf));
    puts(buf);

    nx_object_destroy((NxObject *)adv);
    nx_object_destroy((NxObject *)layout);
    return 0;
}
#endif
