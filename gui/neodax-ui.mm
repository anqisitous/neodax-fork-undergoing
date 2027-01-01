/*
 * neodax-ui — NeoDAX の GUI とは独立に動く最小 CLI。
 *
 * GUI 版 (neodax-viewer.mm) の描画・操作には一切触れない。
 * 別プロセスとして起動し、次を提供する:
 *
 *   windows                        画面上のウィンドウ一覧 (owner/name/id)
 *   capture --app NAME -o FILE     対象アプリの現在の画面を PNG にキャプチャ
 *   display [--app NAME] [-o FILE] 複数バックエンドを試し、最も情報量の多い
 *                                  フレーム (frame/widget 数) をキャプチャして
 *                                  画面/ウィンドウ/タブを可読テキストで出力
 *   tabs    --state PATH           タブ一覧を TSV で出力 (エージェント可読)
 *   close   --state PATH --id ID   選択したタブだけを除去 (base は保持)
 *   fix     --state PATH           閉じられない surface タブを一括除去
 *   simulate --state PATH [--asar ASAR]  アプリのロード結果を再現
 *   serve                          標準入力からコマンドを読む常駐モード
 *
 * キャプチャは screencapture CLI に依存しない。CGWindowListCreateImage を
 * dlsym で直接取得して呼ぶ低レベル経路 (SDK が unavailable でも実行時は
 * シンボルが存在する) を第一候補とし、失敗時のみ screencapture に落ちる。
 */

#import <Cocoa/Cocoa.h>
#include "hexio.hpp"   /* TSV の列は hex で (共通部品。kotoba と同じ 1 か所) */
#import <CoreGraphics/CoreGraphics.h>
#import <ImageIO/ImageIO.h>
#import <ApplicationServices/ApplicationServices.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <dlfcn.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <dirent.h>
#include <set>
#include <unordered_map>
#include <fstream>
#include <sstream>

static std::string nx_trim(const std::string &s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace((unsigned char)s[b])) b++;
    while (e > b && std::isspace((unsigned char)s[e - 1])) e--;
    return s.substr(b, e - b);
}

/* neodax の分類をまとめて使う。個別ヘッダの列挙はビルドもコードも持たない:
 * どの分類を使うかは、この 1 行の include で決まる。 */
#include "integration/nx_all.h"
#include "nx_cli_registry.h"
#include "integration/plan/nx_strategy.hpp"
#include "integration/plan/nx_exits.hpp"
#include "integration/plan/nx_layers.hpp"
#include "integration/plan/nx_give.hpp"
#include "integration/plan/nx_delta.hpp"
#include "integration/plan/nx_stale.hpp"
#include "integration/plan/nx_baro.hpp"
#include "integration/plan/nx_remind.hpp"
#include "integration/plan/nx_vibe_wf.h"
#include "integration/plan/nx_cmd.h"
#include "integration/plan/nx_jump.hpp"
#include "integration/plan/nx_view.hpp"
#include "morph.hpp"
#include "integration/plan/nx_norm.hpp"

/* neodax の検索 (ABD 安全化済み) */
extern "C" int nx_seek(const char *, const char *, const char *, int, int, int, int, FILE *);

#pragma clang diagnostic ignored "-Wdeprecated-declarations"

/* ------------------------------------------------------------------ */
/* 低レベルキャプチャ経路                                              */
/* ------------------------------------------------------------------ */

typedef CGImageRef (*cgwl_create_fn)(CGRect, CGWindowListOption, CGWindowID,
                                     CGWindowImageOption);

static cgwl_create_fn load_cgwl(void) {
    static cgwl_create_fn fn = NULL;
    static int tried = 0;
    if (!tried) {
        tried = 1;
        void *h = dlopen("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics",
                         RTLD_LAZY);
        if (h) fn = (cgwl_create_fn)dlsym(h, "CGWindowListCreateImage");
        /* 予備: private framework 内の別名も試す */
        if (!fn) {
            void *h2 = dlopen("/System/Library/PrivateFrameworks/SkyLight.framework/SkyLight",
                              RTLD_LAZY);
            if (h2) fn = (cgwl_create_fn)dlsym(h2, "CGWindowListCreateImage");
        }
    }
    return fn;
}

static int write_png(CGImageRef img, const char *path) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(
        NULL, (const UInt8 *)path, (CFIndex)strlen(path), false);
    if (!url) return -1;
    CGImageDestinationRef dest = CGImageDestinationCreateWithURL(
        url, CFSTR("public.png"), 1, NULL);
    CFRelease(url);
    if (!dest) return -1;
    CGImageDestinationAddImage(dest, img, NULL);
    Boolean ok = CGImageDestinationFinalize(dest);
    CFRelease(dest);
    return ok ? 0 : -1;
}

/* 画像の「情報量」= エッジ密度 + 色分散。frame/widget が多い画面ほど高い。 */
static double image_score(CGImageRef img) {
    size_t w = CGImageGetWidth(img), h = CGImageGetHeight(img);
    if (w < 2 || h < 2) return 0;
    size_t sw = w > 128 ? 128 : w, sh = h > 128 ? 128 : h;
    unsigned char *buf = (unsigned char *)calloc(sw * sh * 4, 1);
    if (!buf) return 0;
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(buf, sw, sh, 8, sw * 4, cs,
                                             kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(cs);
    if (!ctx) { free(buf); return 0; }
    CGContextDrawImage(ctx, CGRectMake(0, 0, (CGFloat)sw, (CGFloat)sh), img);

    double edge = 0, alpha_sum = 0;
    long cnt = 0;
    for (size_t y = 1; y < sh; y++) {
        for (size_t x = 1; x < sw; x++) {
            const unsigned char *p = &buf[(y * sw + x) * 4];
            const unsigned char *q = &buf[(y * sw + x - 1) * 4];
            const unsigned char *r = &buf[((y - 1) * sw + x) * 4];
            int l1 = p[0] + p[1] + p[2];
            int l2 = q[0] + q[1] + q[2];
            int l3 = r[0] + r[1] + r[2];
            edge += abs(l1 - l2) + abs(l1 - l3);
            alpha_sum += p[3];
            cnt++;
        }
    }
    CGContextRelease(ctx);
    free(buf);
    if (!cnt) return 0;
    double e = edge / (double)cnt / (3.0 * 255.0);
    double a = alpha_sum / (double)cnt / 255.0;
    return e * (a > 0.02 ? 1.0 : 0.0);
}

/* ------------------------------------------------------------------ */
/* ウィンドウ列挙                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
    int    id;
    int    pid;
    int    layer;
    double area;
    double x, y, w, h;
    char   owner[256];
    char   name[256];
} win_t;

static int collect_windows(const char *app, win_t *out, int max) {
    CFArrayRef arr = CGWindowListCopyWindowInfo(
        kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements,
        kCGNullWindowID);
    if (!arr) return 0;
    int n = 0;
    for (CFIndex i = 0; i < CFArrayGetCount(arr) && n < max; i++) {
        CFDictionaryRef d = (CFDictionaryRef)CFArrayGetValueAtIndex(arr, i);
        CFStringRef owner = (CFStringRef)CFDictionaryGetValue(d, kCGWindowOwnerName);
        CFStringRef name  = (CFStringRef)CFDictionaryGetValue(d, kCGWindowName);
        CFNumberRef num   = (CFNumberRef)CFDictionaryGetValue(d, kCGWindowNumber);
        CFNumberRef pid   = (CFNumberRef)CFDictionaryGetValue(d, kCGWindowOwnerPID);
        CFDictionaryRef bnd = (CFDictionaryRef)CFDictionaryGetValue(d, kCGWindowBounds);
        char ob[256] = {0}, nb[256] = {0};
        if (owner) CFStringGetCString(owner, ob, sizeof(ob), kCFStringEncodingUTF8);
        if (name)  CFStringGetCString(name,  nb, sizeof(nb),  kCFStringEncodingUTF8);
        if (app && strstr(ob, app) == NULL) continue;

        win_t w;
        memset(&w, 0, sizeof(w));

        double area = 0;
        if (bnd) {
            CGRect r = CGRectNull;
            if (CGRectMakeWithDictionaryRepresentation(bnd, &r)) {
                area = r.size.width * r.size.height;
                w.x = r.origin.x; w.y = r.origin.y;
                w.w = r.size.width; w.h = r.size.height;
            }
        }
        if (app && area < 20000) continue;  /* 小さすぎる補助ウィンドウ除外 */

        CFNumberRef lay = (CFNumberRef)CFDictionaryGetValue(d, kCGWindowLayer);
        if (lay) CFNumberGetValue(lay, kCFNumberIntType, &w.layer);

        if (num) CFNumberGetValue(num, kCFNumberIntType, &w.id);
        if (pid) CFNumberGetValue(pid, kCFNumberIntType, &w.pid);
        w.area = area;
        snprintf(w.owner, sizeof(w.owner), "%s", ob);
        snprintf(w.name, sizeof(w.name), "%s", nb);
        out[n++] = w;
    }
    CFRelease(arr);
    return n;
}

/* Accessibility から frame/widget 数を数える (深さ制限) */
static int count_ax_tree(AXUIElementRef el, int depth) {
    if (!el || depth > 5) return 0;
    CFTypeRef kids = NULL;
    if (AXUIElementCopyAttributeValue(el, kAXChildrenAttribute, &kids) != kAXErrorSuccess)
        return 0;
    if (!kids) return 0;
    int n = 0;
    if (CFGetTypeID(kids) == CFArrayGetTypeID()) {
        CFArrayRef a = (CFArrayRef)kids;
        n = (int)CFArrayGetCount(a);
        for (CFIndex i = 0; i < CFArrayGetCount(a); i++) {
            AXUIElementRef c = (AXUIElementRef)CFArrayGetValueAtIndex(a, i);
            n += count_ax_tree(c, depth + 1);
        }
    }
    CFRelease(kids);
    return n;
}

static int count_widgets(int pid) {
    if (pid <= 0) return 0;
    AXUIElementRef app = AXUIElementCreateApplication((pid_t)pid);
    if (!app) return 0;
    int n = count_ax_tree(app, 0);
    CFRelease(app);
    return n;
}

/* ------------------------------------------------------------------ */
/* 複数候補を試して最良フレームを選ぶ                                  */
/* ------------------------------------------------------------------ */

static int capture_best(const char *app, const char *out, FILE *report) {
    cgwl_create_fn create = load_cgwl();
    win_t wins[64];
    int nw = collect_windows(app, wins, 64);
    double best_score = -1;
    CGImageRef best_img = NULL;
    int best_id = 0, best_widgets = 0;

    if (create && nw > 0) {
        for (int i = 0; i < nw; i++) {
            CGImageRef img = create(CGRectNull, kCGWindowListOptionIncludingWindow,
                                    (CGWindowID)wins[i].id,
                                    kCGWindowImageBoundsIgnoreFraming);
            if (!img) continue;
            double sc = image_score(img);
            int widgets = count_widgets(wins[i].pid);
            /* frame/widget が多いウィンドウを優先 */
            double total = sc + widgets * 0.0025;
            if (report)
                fprintf(report,
                        "    candidate win=%d owner=%s score=%.4f widgets=%d\n",
                        wins[i].id, wins[i].owner, sc, widgets);
            if (total > best_score) {
                if (best_img) CGImageRelease(best_img);
                best_score = total;
                best_img = img;
                best_id = wins[i].id;
                best_widgets = widgets;
            } else {
                CGImageRelease(img);
            }
        }
    }

    /* 対象ウィンドウが取れない場合は画面全体を低レベルで */
    if (!best_img && create) {
        best_img = create(CGRectInfinite, kCGWindowListOptionOnScreenOnly,
                          kCGNullWindowID, kCGWindowImageBestResolution);
        if (best_img) best_score = image_score(best_img);
    }

    if (best_img) {
        int rc = write_png(best_img, out);
        if (report)
            fprintf(report, "    backend=CoreGraphics(dlsym) win=%d widgets=%d score=%.4f\n",
                    best_id, best_widgets, best_score);
        CGImageRelease(best_img);
        if (rc == 0) return 0;
    }

    /* 最終 fallback: それでも取れなければ screencapture */
    if (report) fprintf(report, "    backend=screencapture(fallback)\n");
    char cmd[4600];
    snprintf(cmd, sizeof(cmd), "/usr/sbin/screencapture -x '%s' 2>/dev/null", out);
    return system(cmd) == 0 ? 0 : -1;
}

/* ------------------------------------------------------------------ */
/* 表示系コマンド                                                      */
/* ------------------------------------------------------------------ */

static void cmd_windows(void) {
    win_t wins[256];
    int n = collect_windows(NULL, wins, 256);
    printf("WINID\tPID\tAREA\tOWNER\tNAME\n");
    for (int i = 0; i < n; i++)
        printf("%d\t%d\t%.0f\t%s\t%s\n",
               wins[i].id, wins[i].pid, wins[i].area, wins[i].owner, wins[i].name);
}

/* ------------------------------------------------------------------ */
/* 状態系コマンド                                                      */
/* ------------------------------------------------------------------ */

/* 状態の場所を自動で見つける。
 *
 * 以前は --state "$HOME/Library/Application Support/.../Local Storage/leveldb"
 * を毎回打つ必要があり、綴りを間違えると「直せていない」ように見えた。
 * 既知のアプリ状態ディレクトリを順に確かめ、CURRENT を持つ leveldb を返す。
 * 見つからなければ NULL (呼び出し側がエラーを出す)。
 */
static const char *resolve_state_path(void) {
    static char found[PATH_MAX];
    static int tried = 0;
    if (tried) return found[0] ? found : NULL;
    tried = 1;

    const char *home = getenv("HOME");
    if (!home) return NULL;

    /* 優先順: DeepAI Code の現行 → 旧名 → VS Code 系。
       CURRENT があるものだけを「実在するストア」とみなす。 */
    static const char *suffixes[] = {
        "Library/Application Support/deepai-code-v2/Local Storage/leveldb",
        "Library/Application Support/DeepAI Code/Local Storage/leveldb",
        "Library/Application Support/deepai-code/Local Storage/leveldb",
        NULL,
    };
    for (int i = 0; suffixes[i]; i++) {
        char cand[PATH_MAX];
        snprintf(cand, sizeof(cand), "%s/%s", home, suffixes[i]);
        char cur[PATH_MAX];
        snprintf(cur, sizeof(cur), "%s/CURRENT", cand);
        if (access(cur, R_OK) == 0) {
            snprintf(found, sizeof(found), "%s", cand);
            return found;
        }
    }
    return NULL;
}

/* --state が無ければ自動解決する。解決できなければ NULL。 */
static const char *state_or_default(const char *given, const char *cmd) {
    if (given) return given;
    const char *auto_path = resolve_state_path();
    if (auto_path) {
        fprintf(stderr, "  [%s] --state 未指定: %s を使用\n", cmd, auto_path);
        return auto_path;
    }
    fprintf(stderr, "%s: --state required (既定の状態ディレクトリも見つからない)\n", cmd);
    return NULL;
}

static void dump_tabs_path(const char *path) {
    char *state = nx_deepai_load_state(path);
    if (!state) { printf("ERROR: no state at %s\n", path); return; }
    printf("STATE_SOURCE\t%s\n", path);
    nx_deepai_dump_state(state, stdout);
    free(state);
}

static int key_has_suffix(const char *key, size_t len, const char *suffix) {
    size_t sl = strlen(suffix);
    return (len >= sl) && (memcmp(key + len - sl, suffix, sl) == 0);
}

/* キーを表示用にエスケープする (非表示文字は \xNN)。 */
static void escape_key(const char *key, size_t len, char *dst, size_t cap) {
    size_t w = 0;
    for (size_t k = 0; k < len && w + 5 < cap; k++) {
        unsigned char c = (unsigned char)key[k];
        if (c >= 0x20 && c < 0x7f) dst[w++] = (char)c;
        else w += (size_t)snprintf(dst + w, cap - w, "\\x%02x", c);
    }
    dst[w] = 0;
}

/* KV ストアのキーを一覧する (診断用)。
 *
 * キーは NUL を含むバイナリ (例: "_deepai-code://app\x00\x01deepai-code:...")。
 * そのまま printf すると切れるので、非表示文字を \xNN で出す。
 * seq と生存 (削除レコード尊重) も併記し、「どのキーが値を握っているか」を
 * シェルの grep ではなく C 側で確定できるようにする。 */
static void cmd_keys(const char *path) {
    char **keys = NULL;
    size_t *lens = NULL;
    int n = nx_state_list_keys(path, NULL, &keys, &lens, 256);
    printf("STATE_SOURCE\t%s\n", path);
    printf("MAX_SEQ\t%llu\n", nx_state_max_seq(path, NULL));
    printf("COUNT\t%d\n", n);
    for (int i = 0; i < n; i++) {
        char shown[512];
        escape_key(keys[i], lens[i], shown, sizeof(shown));
        /* キーごとの seq。MAX_SEQ は全キーの最大値なので、どのキーが
           その値を持っているかが見えないと、書き込み先の seq を
           間違える (workspace-tabs の最大と全体の最大は違う)。

           照合には shown (表示用にエスケープした文字列) ではなく
           keys[i] (生バイト) を渡す。キーには NUL が含まれるので、
           エスケープ後の文字列で探すと見つからない (seq=0 になる)。 */
        printf("KEY\t%zu\t%s\tseq=%llu\n", lens[i], shown,
               nx_state_max_seq_bytes(path, keys[i], lens[i]));
        free(keys[i]);
    }
    free(keys);
    free(lens);
    printf("LIVE\tworkspace-tabs=%d\tnx-backup=%d\n",
           nx_state_key_is_live(path, "workspace-tabs"),
           nx_state_key_is_live(path, "nx-backup"));

    /* 実際に読み書きに使われるキー。ここが .nx-backup を指すと、
     * 修復結果が本体ではなく退避側に書かれ、本体は孤児のまま残る。
     * これが「直しても復活する」の原因なので、常に見えるようにする。 */
    size_t rklen = 0;
    char *rk = nx_state_find_key(path, "workspace-tabs", &rklen);
    if (rk) {
        char shown[512];
        escape_key(rk, rklen, shown, sizeof(shown));
        printf("RESOLVED_KEY\t%s\n", shown);
        printf("RESOLVED_IS_BACKUP\t%d\n",
               (rklen > 0 && (key_has_suffix(rk, rklen, ".nx-backup"))) ? 1 : 0);
        free(rk);
    } else {
        printf("RESOLVED_KEY\t(none)\n");
    }
}

static void do_simulate(const char *path, const char *asar) {
    char *state = nx_deepai_load_state(path);
    if (!state) { printf("ERROR: no state at %s\n", path); return; }
    nx_sim_run(state, nx_sim_profile_deepai(), asar, stdout);
    free(state);
}

/* ------------------------------------------------------------------ */
/* 画面再現 (キャプチャ無し)                                          */
/* ------------------------------------------------------------------ */

/* レイアウトを CoreGraphics で PNG に描画する。 */
static int render_layout_png(const nx_ui_layout_t *l, const char *path) {
    size_t w = (size_t)l->width, h = (size_t)l->height;
    unsigned char *buf = (unsigned char *)calloc(w * h * 4, 1);
    if (!buf) return -1;
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(buf, w, h, 8, w * 4, cs,
                                             kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(cs);
    if (!ctx) { free(buf); return -1; }

    /* 背景 */
    CGContextSetRGBFillColor(ctx, 0.10, 0.11, 0.13, 1);
    CGContextFillRect(ctx, CGRectMake(0, 0, l->width, l->height));

    for (int i = 0; i < l->n_nodes; i++) {
        const nx_ui_node_t *n = &l->nodes[i];
        double x = n->x, y = l->height - (n->y + n->h);
        switch (n->kind) {
            case 0: CGContextSetRGBFillColor(ctx, 0.20, 0.22, 0.26, 1); break;
            case 1: CGContextSetRGBFillColor(ctx, 0.25, 0.45, 0.80, 1); break;
            case 2: CGContextSetRGBFillColor(ctx, 0.30, 0.65, 0.40, 1); break;
            case 3: CGContextSetRGBFillColor(ctx, 0.30, 0.32, 0.36, 1); break;
            case 4: CGContextSetRGBFillColor(ctx, 0.80, 0.25, 0.25, 1); break;
            case 5: CGContextSetRGBFillColor(ctx, 0.17, 0.18, 0.22, 1); break;
            default: CGContextSetRGBFillColor(ctx, 0.14, 0.15, 0.18, 1); break;
        }
        CGContextFillRect(ctx, CGRectMake(x, y, n->w, n->h));
        CGContextSetRGBStrokeColor(ctx, 0.45, 0.50, 0.60, 1);
        CGContextStrokeRect(ctx, CGRectMake(x + 0.5, y + 0.5, n->w - 1, n->h - 1));
        /* ラベル (簡易ピクセルフォント代わりに罫線で表現できないため省略) */
    }
    /* エッジ */
    CGContextSetRGBStrokeColor(ctx, 0.60, 0.60, 0.40, 1);
    CGContextSetLineWidth(ctx, 2);
    for (int i = 0; i < l->n_edges; i++) {
        const nx_ui_edge_t *e = &l->edges[i];
        CGContextMoveToPoint(ctx, e->x1, l->height - e->y1);
        CGContextAddLineToPoint(ctx, e->x2, l->height - e->y2);
    }
    CGContextStrokePath(ctx);

    CGImageRef img = CGBitmapContextCreateImage(ctx);
    CGContextRelease(ctx);
    int rc = img ? write_png(img, path) : -1;
    if (img) CGImageRelease(img);
    free(buf);
    return rc;
}

/* 修復済み JSON を永続層へ書き戻す。
   KV ストア (LevelDB) のリーダ/ライタは削除したため、
   ここでは修復済み JSON をファイルに書くだけに留める (ストアには触らない)。 */
static int write_fixed_to_leveldb(const char *state_path, const char *key_hint,
                                  const char *fixed, int live) {
    (void)key_hint; (void)live;
    char out[4200];
    snprintf(out, sizeof(out), "%s.fixed.json", state_path);
    FILE *fp = fopen(out, "wb");
    if (!fp) {
        printf("  [apply] cannot write %s\n", out);
        return -1;
    }
    fwrite(fixed, 1, strlen(fixed), fp);
    fclose(fp);
    printf("  [apply] KV 書き戻しは削除。修復済み JSON: %s\n", out);
    return -1;
}

/* 修復した state を LevelDB へ書き戻す。 */
static void cmd_apply(const char *state_path, const char *key_hint,
                      const char *tab_id, int live) {
    /* 1) 現在のタブ状態を読み、修復 JSON を得る。
          tab_id 指定時はそのタブだけを除去、未指定時は stale surface を除去。 */
    char *state = nx_deepai_load_state(state_path);
    if (!state) { printf("ERROR: no state at %s\n", state_path); return; }
    char *fixed = NULL;
    int nrem = 0;
    int rc0 = tab_id
        ? nx_deepai_remove_tab_json(state, strlen(state), tab_id, &fixed, &nrem, stdout)
        : nx_deepai_fix_json(state, strlen(state), &fixed, &nrem, stdout);
    if (rc0 != 0) {
        printf("ERROR: cannot build fixed state\n");
        free(state);
        return;
    }
    printf("  [apply] tabs removed: %d%s\n", nrem, tab_id ? " (selected)" : " (stale surface)");
    if (nrem == 0) { free(state); free(fixed); printf("  [apply] nothing to write\n"); return; }
    write_fixed_to_leveldb(state_path, key_hint, fixed, live);
    free(fixed);
    free(state);
}

/* 指定 id のタブを「無条件に」永続層から削除し、稼働中ストアにも反映する。

   なぜ apply では足りないか:
     - fix / apply(stale) / heal は「所有者スレッドが死んでいる surface」しか
       対象にしない。所有者スレッドが生きているタブは nrem=0 になり、
       何も書き込まれない。ユーザーが × で閉じられないタブはまさにこの
       ケースなので、永久に消えない。
     - 永続層だけ直しても、稼働中 renderer がメモリに持った状態を次の
       persist で書き戻すため復活する。
   よって「id 指定の無条件削除 + 永続層 + メモリ」を一度に行う。 */
extern "C" int nx_advise_tabs(const char *source, const char *state_json,
                             const char *check_id, FILE *out);
extern "C" int nx_advise_tab_can_delete(const char *state_json, const char *id,
                                     char *why_out, size_t why_cap);

/* 自発解析: 対象 (store / 状態ファイル) から事実を集めて計画まで出す。
   特定のタブ名に依存しない。CLI はこの 1 関数だけを呼ぶ。 */
extern "C" int nx_plan_analyze_store(const char *state_path, FILE *out);
extern "C" int nx_plan_repair(const char *state_path, FILE *out);
extern "C" int nx_plan_analyze_case(const char *kind, const char *path,
                                    const char *case_name, FILE *out);
extern "C" int nx_plan_analyze_commit(const char *rev, FILE *out);
static void cmd_delete(const char *state_path, const char *tab_id,
                       const char *app, const char *store, const char *key,
                       int live, int no_store_sync, int force);

/* 壊れているタブをまとめて消す。
   1 件ずつ delete を呼ぶと、chat ごとに 1 回書くことになり、
   その途中で復元経路が走ると戻ってしまう。
   ここでは 1 回の状態読み込みで全部の id を集め、1 回で書く。 */
static char *read_live_state(const char *key);
static int state_tab_count(const char *json);
static int state_has_tab_id(const char *json, const char *id);

static void cmd_delete_stale(const char *state_path, const char *app,
                             const char *store, const char *key,
                             int live, int force) {
    /* 稼働中はメモリが現在値。ディスクの遅れを基準にすると、
       消したはずのタブを別のタブとして書き戻す。 */
    char *state = NULL;
    char *live_state = NULL;
    int base_live = 0;
    if (live) {
        live_state = read_live_state(key);
        if (live_state && strstr(live_state, "\"tabs\"")) {
            state = live_state;
            base_live = 1;
        } else {
            free(live_state);
            live_state = NULL;
        }
    }
    if (!state) state = nx_deepai_load_state(state_path);
    if (!state) { printf("ERROR: no state at %s\n", state_path); return; }
    int tabs_before = state_tab_count(state);
    printf("  [delete-stale] base: %s (tabs=%d)\n",
           base_live ? "live store" : "disk snapshot", tabs_before);

    /* 消す id を全部集める。format を推測せず、実体の index から引く。
       nx_residual_stale_indices が「未解決参照か重複を持つ実体」を返す。 */
    std::vector<std::string> ids;
    {
        nx_residual_map_t m;
        if (nx_residual_collect(state, &m) != 0) { free(state); return; }
        int *stale = nullptr;
        int ns = nx_residual_stale_indices(&m, &stale);
        for (int i = 0; i < ns; i++) {
            int idx = stale[i];
            if (idx < 0 || (size_t)idx >= m.n_entities) continue;
            /* 所有者が生きている surface は壊れていないので消さない。 */
            char why[256] = {0};
            if (m.entities[idx].id[0] &&
                nx_advise_tab_can_delete(state, m.entities[idx].id, why, sizeof why))
                ids.push_back(m.entities[idx].id);
        }
        free(stale);
        nx_residual_free(&m);
    }

    if (ids.empty()) {
        printf("  [delete-stale] 消す対象は無い\n");
        free(state);
        return;
    }

    printf("  [delete-stale] 対象 %zu 件\n", ids.size());
    for (auto &id : ids) printf("    %s\n", id.c_str());

    /* 1 回でまとめて消す。 */
    char *cur = state;
    int total = 0;
    for (auto &id : ids) {
        char *next = NULL;
        int nrem = 0;
        if (nx_deepai_remove_kindred_json(cur, strlen(cur), id.c_str(), &next,
                                          &nrem, NULL) != 0)
            continue;
        if (cur != state) free(cur);
        cur = next;
        total += nrem;
    }

    if (total > 0 && cur) {
        write_fixed_to_leveldb(state_path, key, cur, live);
        printf("  [delete-stale] まとめて %d 件消した (live=%d)\n", total, live);

        /* 永続層だけ書いても、稼働中メモリが次の persist で戻す。
           メモリ側も同じ値にし、成否はメモリで確かめる。 */
        if (live) {
            nx_appfix_profile_t prof = *nx_appfix_default_profile();
            if (app) prof.app_name = app;
            if (store) prof.store_substr = store;
            if (key) prof.key = key;
            printf("  [delete-stale] syncing live store (no reload)\n");
            nx_appfix_apply(&prof, cur, strlen(cur), stdout);
            char *now = read_live_state(key);
            if (now) {
                int after = state_tab_count(now);
                int left = 0;
                for (auto &id : ids)
                    if (state_has_tab_id(now, id.c_str())) left++;
                if (after >= 0 && after < tabs_before && left == 0) {
                    printf("  [delete-stale] verified live store: tabs %d -> %d\n",
                           tabs_before, after);
                } else {
                    printf("  [delete-stale] LIVE VERIFY FAILED: tabs %d -> %d, %d id left\n",
                           tabs_before, after, left);
                }
                free(now);
            }
        }
    }
    if (cur && cur != state) free(cur);
    free(state);
}

/* renderer の CDP 応答は文字列を二重にエスケープして返す。
   1 段だけ戻す (中の JSON はそのまま残す)。 */
static char *unescape_one_json_layer(const char *esc) {
    if (!esc) return NULL;
    size_t n = strcspn(esc, "\r\n");
    char *lit = (char *)malloc(n + 3);
    if (!lit) return NULL;
    lit[0] = '"';
    memcpy(lit + 1, esc, n);
    lit[n + 1] = '"';
    lit[n + 2] = 0;
    nx_json_t *j = nx_json_parse(lit, n + 2);
    char *out = NULL;
    if (j && j->type == NX_JSON_STR && j->str) out = strdup(j->str);
    nx_json_free(j);
    free(lit);
    return out;
}

/* 稼働中ストアの「今の値」を読む。

   なぜディスクではなくこちらを基準にするか:
     Chromium の localStorage は setItem してから非同期で LevelDB に
     書く。直後にディスクを読むと、まだ古い値が残っている。その古い値
     を基準に 2 件目を削除すると、1 件目で消したタブがそこに含まれて
     いるため「復元」される。稼働中ならメモリ側が唯一の現在値。 */
static char *read_live_state(const char *key) {
    char *buf = NULL;
    size_t len = 0;
    FILE *ms = open_memstream(&buf, &len);
    if (!ms) return NULL;
    nx_appfix_profile_t prof = *nx_appfix_default_profile();
    if (key && *key) prof.key = key;
    int rc = nx_appfix_read(&prof, ms);
    fclose(ms);
    if (rc != 0 || !buf) { free(buf); return NULL; }

    char *out = NULL;
    const char *p = strstr(buf, "[renderer] result: ");
    if (p) {
        p += strlen("[renderer] result: ");
        char *raw = unescape_one_json_layer(p);
        if (raw) {
            nx_json_t *root = nx_json_parse(raw, strlen(raw));
            const nx_json_t *results = nx_json_get(root, "results");
            const nx_json_t *first = results ? nx_json_at(results, 0) : NULL;
            const char *inner = first ? nx_json_str(first) : NULL;
            if (inner) {
                nx_json_t *sig = nx_json_parse(inner, strlen(inner));
                const char *val = sig ? nx_json_str(nx_json_get(sig, "value")) : NULL;
                if (val && *val) out = strdup(val);
                nx_json_free(sig);
            }
            nx_json_free(root);
            free(raw);
        }
    }
    free(buf);
    return out;
}

/* state JSON のタブ数 (-1 は解釈不能)。 */
static int state_tab_count(const char *json) {
    if (!json) return -1;
    nx_json_t *root = nx_json_parse(json, strlen(json));
    if (!root) return -1;
    const nx_json_t *st = nx_json_get(root, "state");
    const nx_json_t *tabs = st ? nx_json_get(st, "tabs") : NULL;
    int n = (tabs && tabs->type == NX_JSON_ARR) ? (int)tabs->n : -1;
    nx_json_free(root);
    return n;
}

/* state JSON に id のタブが残っているか。 */
static int state_has_tab_id(const char *json, const char *id) {
    if (!json || !id) return 0;
    nx_json_t *root = nx_json_parse(json, strlen(json));
    if (!root) return 0;
    const nx_json_t *st = nx_json_get(root, "state");
    const nx_json_t *tabs = st ? nx_json_get(st, "tabs") : NULL;
    int found = 0;
    for (size_t i = 0; tabs && tabs->type == NX_JSON_ARR && i < tabs->n; i++) {
        const nx_json_t *tid = nx_json_get(nx_json_at(tabs, i), "id");
        if (tid && nx_json_str(tid) && strcmp(nx_json_str(tid), id) == 0) {
            found = 1;
            break;
        }
    }
    nx_json_free(root);
    return found;
}

static void cmd_delete(const char *state_path, const char *tab_id,
                       const char *app, const char *store, const char *key,
                       int live, int no_store_sync, int force) {
    if (!tab_id) { printf("delete: --id required\n"); return; }

    /* 稼働中なら、ディスク (遅れて書かれる) ではなくメモリの現在値を
       基準にする。連続削除で前の削除が戻るのを防ぐ。 */
    char *state = NULL;
    char *live_before = NULL;
    int base_live = 0;
    if (live && !no_store_sync) {
        live_before = read_live_state(key);
        if (live_before && strstr(live_before, "\"tabs\"")) {
            state = live_before;
            base_live = 1;
        } else {
            free(live_before);
            live_before = NULL;
        }
    }
    if (!state) state = nx_deepai_load_state(state_path);
    if (!state) { printf("ERROR: no state at %s\n", state_path); return; }
    int tabs_before = state_tab_count(state);
    printf("  [delete] base: %s (tabs=%d)\n",
           base_live ? "live store" : "disk snapshot", tabs_before);

    /* 0) 消す前に「壊れている根拠」を確かめる。
          ここを飛ばして削除するのが以前の失敗だった。
          所有者スレッドが生きている surface は壊れていないので、
          勝手に消してはいけない (アプリが自分で閉じられる)。 */
    printf("  [delete] advisory (before touching anything):\n");
    nx_advise_tabs(state_path, state, NULL, stdout);
    {
        char why[256] = {0};
        int ok = nx_advise_tab_can_delete(state, tab_id, why, sizeof(why));
        if (!ok && !force) {
            printf("  [delete] REFUSED: %s\n", why);
            printf("  [delete] このタブは壊れていないため削除しません。\n");
            printf("  [delete] それでも消すなら --force を付けてください。\n");
            free(state);
            return;
        }
        if (!ok && force) {
            printf("  [delete] forced despite: %s\n", why);
        } else {
            printf("  [delete] removable: %s\n", why);
        }
    }

    char *fixed = NULL;
    int nrem = 0;
    if (nx_deepai_remove_kindred_json(state, strlen(state), tab_id, &fixed, &nrem,
                                  stdout) != 0) {
        printf("ERROR: cannot build fixed state\n");
        free(state);
        return;
    }
    free(state);
    printf("  [delete] tabs removed: %d (id=%s)\n", nrem, tab_id);
    if (nrem == 0) {
        /* 本体にはもう居ない。ただし退避コピーに残っている可能性があるので
           そちらは掃除する (残っていれば別の経路で復活しうる)。 */
        printf("  [delete] id not present in current state; checking backups\n");
        free(fixed);
        fixed = NULL;
    }

    /* 1) 永続層 (LevelDB)。seq は実 max+1 を使う。 */
    int rc = -1;
    if (fixed) rc = write_fixed_to_leveldb(state_path, key, fixed, live);

    /* 1b) 退避コピー (<key>.nx-backup) の tombstone 掃除は
           KV 書き戻しの削除に伴い行わない。 */

    /* 2) 稼働中ストア (reload せず、メモリ側も同じ値にする)。
          これをしないと次の persist で復活する。 */
    if (!no_store_sync && fixed) {
        nx_appfix_profile_t prof = *nx_appfix_default_profile();
        if (app) prof.app_name = app;
        if (store) prof.store_substr = store;
        if (key) prof.key = key;
        printf("  [delete] syncing live store (no reload)\n");
        nx_appfix_apply(&prof, fixed, strlen(fixed), stdout);

        /* ディスクの再読は Chromium の非同期フラッシュに負ける。
           成否は「メモリ上の現在値」で判定する。 */
        char *now = read_live_state(key);
        if (now) {
            int after = state_tab_count(now);
            int still = state_has_tab_id(now, tab_id);
            if (after >= 0 && after < tabs_before && !still) {
                printf("  [delete] verified live store: tabs %d -> %d\n",
                       tabs_before, after);
                rc = 0;
            } else {
                printf("  [delete] LIVE VERIFY FAILED: tabs %d -> %d, id %s\n",
                       tabs_before, after, still ? "still present" : "gone");
                rc = -1;
            }
            free(now);
        } else {
            printf("  [delete] live store unreadable; using disk verification\n");
        }
    }

    printf("  [delete] %s\n",
           fixed ? (rc == 0 ? "persisted" : "PERSIST FAILED")
                 : "nothing to persist (backups checked)");
    free(fixed);
}

/* 閉じられない surface タブを検出するだけ (変更しない)。 */
static void cmd_check(const char *state_path) {
    char *state = nx_deepai_load_state(state_path);
    if (!state) { printf("ERROR: no state at %s\n", state_path); return; }
    int n = nx_deepai_detect_json(state, strlen(state), stdout);
    printf("  [check] stuck surface tabs: %d\n", n);
    free(state);
}

/* node — コマンドをノード経由で呼ぶ。
   neodax 自身が持っているコマンドを、判断ノードから使えることを確かめる。
   同じコマンドの中身を 2 つ持たないための入口。 */
static int cmd_node(int argc, char **argv) {
    if (argc < 3) {
        printf("node: コマンド名が必要 (例: node tabs / node keys / node advise --count)\n");
        return 2;
    }
    std::vector<std::string> a;
    for (int i = 2; i < argc; i++) a.push_back(argv[i]);
    std::string head = a[0];
    if (head == "node") { printf("node: node を node で呼ばない\n"); return 2; }

    nx::NodeResult r = nx::node::run(a);
    printf("%s", r.out.c_str());
    printf("--node cmd=%s rc=%d bytes=%zu\n", head.c_str(), r.rc, r.out.size());
    if (!r.ok()) printf("--node error: %s\n", r.err.c_str());
    return r.rc;
}
/* ------------------------------------------------------------------ */
/* splice — データを集め、固定の検査プログラムに渡して実行する           */
/* ------------------------------------------------------------------ */

/* 設計:

   前の版はノードを抽象クラスにして、各ノードが「自分を検査する C++ 」を
   書き出していた。その形は 2 つ無駄があった:

     1. ノードごとに C++ の文字列を持つので、ノードを足すたびに
        生成するコードの書き方を揃える必要があった (継承で強制していた)。
     2. 生成コードのハッシュをキーにバイナリを焼いていたが、生成コードは
        ほぼ固定の土台で、差分は「どの if を出すか」だけ。データが変わって
        ノードが 1 つ抜けるだけで別ハッシュになり、同じ論理のバイナリが
        何個もできる。ハッシュ単位で焼く意味が薄い。

   そこで役割を分ける (継承ではなく委譲):

     Producer  : 事実を集めて TSV 行を出すだけ。検査の論理を持たない
     Checker   : 検査の論理を全部持つ 1 本の固定プログラム (ソースは定数)
     Splice    : Producer から行を受け取り、Checker に stdin で渡して実行

   検査の追加は Checker のソースを 1 行足すだけで、Producer は増やさない。
   バイナリは Checker のソース (バージョン) 単位で 1 個。データでは変わらない。 */

/* ---- Producer: 事実を集めるだけ。判定はしない ---- */
struct Facts {
    char resolved[4096];     /* 解決先キー (\xNN エスケープ済み) */
    int  is_backup;          /* 解決先が退避コピーか */
    int  live;               /* 本体キーが生きているか */
    int  backup_live;        /* 退避キーが生きているか */
    unsigned long long max_seq;
    int  n_tabs;             /* タブ数 (読めなければ -1) */
    int  n_stuck;            /* 残滓数 (読めなければ -1) */
};

/* 観測して Facts を埋める。ここだけが状態に触る。 */
static void splice_observe(Facts *f, const char *state_path, const char *key_hint) {
    memset(f, 0, sizeof *f);
    f->n_tabs = f->n_stuck = -1;

    char dir[4096];
    snprintf(dir, sizeof(dir), "%s", state_path ? state_path : "");
    {
        char cur[4200];
        snprintf(cur, sizeof cur, "%s/CURRENT", dir);
        FILE *fp = fopen(cur, "rb");
        if (fp) fclose(fp);
        else { char *sl = strrchr(dir, '/'); if (sl) *sl = 0; }
    }
    const char *hint = key_hint && *key_hint ? key_hint : "workspace-tabs";

    size_t rklen = 0;
    char *resolved = nx_state_find_key(dir, hint, &rklen);
    if (resolved) {
        size_t w = 0;
        for (size_t i = 0; i < rklen && w + 5 < sizeof f->resolved; i++) {
            unsigned char c = (unsigned char)resolved[i];
            if (c >= 0x20 && c < 0x7f && c != '\t' && c != '\\') f->resolved[w++] = (char)c;
            else w += (size_t)snprintf(f->resolved + w, sizeof f->resolved - w, "\\x%02x", c);
        }
        f->resolved[w] = 0;
        f->is_backup = (rklen >= 10 && memcmp(resolved + rklen - 10, ".nx-backup", 10) == 0);
    }
    free(resolved);
    f->live = nx_state_key_is_live(dir, hint);
    f->backup_live = nx_state_key_is_live(dir, "nx-backup");
    f->max_seq = nx_state_max_seq(dir, hint);

    char *state = nx_deepai_load_state(state_path);
    if (!state) return;
    char *dummy = NULL; size_t dlen = 0;
    FILE *dev = open_memstream(&dummy, &dlen);
    if (dev) { f->n_stuck = nx_deepai_detect_json(state, strlen(state), dev); fclose(dev); }
    free(dummy);
    nx_json_t *root = nx_json_parse(state, strlen(state));
    if (root) {
        const nx_json_t *s = nx_json_get(root, "state");
        const nx_json_t *tabs = nx_json_get(s ? s : root, "tabs");
        if (tabs && tabs->type == NX_JSON_ARR) f->n_tabs = (int)tabs->n;
        nx_json_free(root);
    }
    free(state);
}

/* Facts を TSV にする。3 列 <kind>\t<key>\t<value> に揃えるだけ。 */
static void splice_emit_data(FILE *o, const Facts *f) {
    fprintf(o, "resolved\tworkspace-tabs\t%s\n", f->resolved[0] ? f->resolved : "-");
    fprintf(o, "is_backup\tworkspace-tabs\t%d\n", f->is_backup);
    fprintf(o, "live\tworkspace-tabs\t%d\n", f->live);
    fprintf(o, "backup_live\tnx-backup\t%d\n", f->backup_live);
    fprintf(o, "max_seq\tworkspace-tabs\t%llu\n", f->max_seq);
    fprintf(o, "tabs\tworkspace-tabs\t%d\n", f->n_tabs);
    fprintf(o, "stuck\tworkspace-tabs\t%d\n", f->n_stuck);
}

/* ---- Checker: 検査の論理を全部持つ 1 本の固定プログラム ----
   ここが唯一「判定」を書く場所。データは stdin から読む。
   バージョンを上げるときだけ NX_CHECKER_VER を変える。 */
#define NX_CHECKER_VER "1"

static const char *splice_checker_src(void) {
    return
    "// neodax checker " NX_CHECKER_VER " — 固定。データは stdin から読む。\n"
    "#include <cstdio>\n"
    "#include <cstring>\n"
    "#include <cstdlib>\n"
    "#include <string>\n"
    "#include <map>\n"
    "\n"
    "static std::map<std::string,std::string> R;\n"
    "static long long num(const char *k){auto i=R.find(k);return i==R.end()?-1:atoll(i->second.c_str());}\n"
    "static const char *str(const char *k){auto i=R.find(k);return i==R.end()?\"\":i->second.c_str();}\n"
    "static int load(FILE *f){char b[65536];int n=0;\n"
    "  while(fgets(b,sizeof b,f)){size_t L=strlen(b);\n"
    "    while(L&&(b[L-1]=='\\n'||b[L-1]=='\\r'))b[--L]=0;\n"
    "    if(!L)continue;char*a=strchr(b,'\\t');if(!a)continue;*a=0;\n"
    "    char*c=strchr(a+1,'\\t');if(!c)continue;*c=0;\n"
    "    R[b]=std::string(c+1);n++;}return n;}\n"
    "\n"
    "int main(void){\n"
    "  int n=load(stdin);\n"
    "  printf(\"RECORDS=%d\\n\",n);\n"
    "  printf(\"resolved_key=%s\\n\",str(\"resolved\"));\n"
    "  int findings=0;\n"
    "  if(num(\"is_backup\")==1){printf(\"FINDING 解決先が退避コピー (.nx-backup)\\n\");findings++;}\n"
    "  if(num(\"max_seq\")>=100000000LL){printf(\"FINDING seq が異常に大きい\\n\");findings++;}\n"
    "  if(num(\"stuck\")>0&&num(\"live\")==1){printf(\"FINDING 残滓があり、キーも生きている\\n\");findings++;}\n"
    "  if(num(\"tabs\")<0&&num(\"live\")==1){printf(\"FINDING キーは生きているがタブを解釈できない\\n\");findings++;}\n"
    "  printf(\"FINDINGS=%d\\n\",findings);\n"
    "  return findings?1:0;\n"
    "}\n";
}

/* ---- キャッシュ: 観測の冗長を避ける ----
   同じ状態を何度も観測し直すのは無駄。状態そのものの指紋 (キーの最大 seq と
   ディレクトリの mtime) が前回と同じなら、前回の Facts と TSV を使い回す。
   指紋が変わったときだけ観測し直す。

   注意: ここで省くのは「観測」だけで、判定は毎回行う。判定は安い (4ms) し、
   状態が変わっていないことを確かめた上で走らせたいから。 */

struct SpliceCache {
    unsigned long long fp;      /* 状態の指紋 */
    int                valid;   /* 指紋が有効か */
    Facts              f;
    char               data[8192];  /* TSV そのもの */
    size_t             data_len;
};
static SpliceCache g_cache;

/* 状態の指紋。ディレクトリなら mtime とファイル数、ファイルなら mtime とサイズ。
   seq も混ぜる (書き込みで seq が進むため、最も敏感)。 */
static unsigned long long state_fingerprint(const char *state_path) {
    unsigned long long h = 1469598103934665603ULL;
    struct stat st;
    if (!state_path || stat(state_path, &st) != 0) return 0;
    h = (h ^ (unsigned long long)st.st_mtime) * 1099511628211ULL;
    h = (h ^ (unsigned long long)st.st_size) * 1099511628211ULL;
    char dir[4096];
    snprintf(dir, sizeof dir, "%s", state_path);
    if (S_ISDIR(st.st_mode)) {
        char cur[4200];
        snprintf(cur, sizeof cur, "%s/CURRENT", dir);
        struct stat sc;
        if (stat(cur, &sc) == 0)
            h = (h ^ (unsigned long long)sc.st_mtime) * 1099511628211ULL;
    } else {
        char *sl = strrchr(dir, '/');
        if (sl) *sl = 0;
    }
    unsigned long long seq = nx_state_max_seq(dir, "workspace-tabs");
    h = (h ^ seq) * 1099511628211ULL;
    return h ? h : 1;
}

/* ディレクトリを 1 段だけ作る (mkdir -p を system で呼ばない)。 */
static int ensure_dir(const char *path) {
    if (mkdir(path, 0755) == 0) return 0;
    if (errno == EEXIST) return 0;
    return -1;
}

/* バイナリを直接 exec する (sh -c を挟まない)。stdin に TSV を流す。 */
static int run_checker(const char *bin, const char *dat) {
    int dfd = open(dat, O_RDONLY);
    if (dfd < 0) { printf("--run-failed: cannot open %s\n", dat); return 2; }
    const char *argv[2] = { bin, NULL };
    int rc = 2;
    /* 起動した検査バイナリは、正常でも異常でも必ずグループごと落とす。
       待ち時間は有限 (既定 60 秒) にし、決まらないまま待ち続けない。 */
    if (nx_run_and_reap(argv, dfd, 60000, &rc) != 0) rc = 2;
    close(dfd);
    return rc;
}

/* ---- Bake: チェッカのソースを 1 度だけバイナリにする ----
   キーはソースのバージョンとハッシュ。データでは変わらないので、
   何度観測しても焼き直さない。 */
static int splice_bake_checker(char *out_bin, size_t cap, int verbose) {
    const char *home = getenv("HOME");
    char dir[4096];
    snprintf(dir, sizeof dir, "%s/.neodax/splice", home && *home ? home : ".");
    /* mkdir -p を shell で呼ばない。無ければ作るだけ。 */
    char parent[4096];
    snprintf(parent, sizeof parent, "%s/.neodax", home && *home ? home : ".");
    if (ensure_dir(parent) != 0 && errno != EEXIST) {
        printf("--bake-failed: cannot create %s\n", parent);
        return 1;
    }
    if (ensure_dir(dir) != 0 && errno != EEXIST) {
        printf("--bake-failed: cannot create %s\n", dir);
        return 1;
    }

    const char *src = splice_checker_src();
    unsigned long long h = 1469598103934665603ULL;
    for (const char *p = src; *p; p++) { h ^= (unsigned char)*p; h *= 1099511628211ULL; }
    snprintf(out_bin, cap, "%s/checker-%s-%016llx.bin", dir, NX_CHECKER_VER, h);

    FILE *probe = fopen(out_bin, "rb");
    if (probe) { fclose(probe); if (verbose) printf("--bake: cached\n"); return 0; }

    char cpp[4400];
    snprintf(cpp, sizeof cpp, "%s/checker-%s-%016llx.cpp", dir, NX_CHECKER_VER, h);
    FILE *o = fopen(cpp, "wb");
    if (!o) { printf("--bake-failed: cannot write %s\n", cpp); return 1; }
    fputs(src, o);
    fclose(o);

    char cmd[9000];
    snprintf(cmd, sizeof cmd, "clang++ -std=c++17 -O1 -w '%s' -o '%s' 2>&1", cpp, out_bin);
    if (verbose) printf("--bake: compiling checker\n");
    if (system(cmd) != 0) { printf("--bake-failed: compile error (%s)\n", cpp); return 1; }
    unlink(cpp);
    return 0;
}


/* ---- fold ノード ----
   状態ではなく「折り返しの式」を対象にする。検査コードはここで neodax が書く。
   データは判定に使う入力点だけ。コードとデータを分けたまま焼く。 */
static const char *splice_fold_checker_src(const char *header) {
    /* 大きな 1 本の書式に % を混ぜると、内側の printf 書式まで食われる。
       前置き・include・後置きを分けて連結する。 */
    static char *buf = NULL;
    static char *had = NULL;
    if (had && std::strcmp(had, header) == 0) return buf;
    char *b = NULL;
    size_t n = 0;
    FILE *m = open_memstream(&b, &n);
    if (!m) return "";
    fputs("// neodax checker fold — 仕様式と実装を突き合わせる。データは stdin。\n"
          "#include <cmath>\n#include <cstdio>\n#include <cstdlib>\n"
          "#include <cstring>\n#include <string>\n#include <vector>\n", m);
    fprintf(m, "#include \"%s\"\n", header);
    fputs("\nstatic double spec(double x) {\n"
          "  const double W = 65536.0;\n"
          "  double r = std::fmod(std::fabs(x), W);\n"
          "  if (r <= 32767.0) return x < 0.0 ? -r : r;\n"
          "  return x > 0.0 ? (32767.0 - (r - 32767.0)) : -(32768.0 * 2.0 - r);\n"
          "}\n", m);
    fputs("\nint main(void) {\n"
          "  char b[512];\n"
          "  double sweep = 0.0;\n"
          "  int ncase = 0, findings = 0;\n"
          "  double worst = 0.0; const char *worst_at = \"-\";\n"
          "  while (std::fgets(b, sizeof b, stdin)) {\n"
          "    size_t L = std::strlen(b);\n"
          "    while (L && (b[L-1] == 10 || b[L-1] == 13)) b[--L] = 0;\n"
          "    if (!L) continue;\n"
          "    char *k = std::strchr(b, 9); if (!k) continue; *k = 0;\n"
          "    char *a = std::strchr(k + 1, 9); if (!a) continue; *a = 0;\n"
          "    if (std::strcmp(b, \"sweep\") == 0) { sweep = std::atof(a + 1); continue; }\n"
          "    if (std::strcmp(b, \"case\") != 0) continue;\n"
          "    const double x = std::atof(a + 1);\n"
          "    const double y = (double)bound_comp::fold_value((float)x);\n"
          "    const double d = std::fabs(y - spec(x));\n"
          "    if (d > worst) { worst = d; worst_at = k + 1; }\n"
          "    ncase++;\n"
          "  }\n", m);
    fputs("  printf(\"cases=%d\\n\", ncase);\n"
          "  if (ncase == 0) { printf(\"FINDING 入力点が 0 件\\n\"); findings++; }\n"
          "  if (worst > 1.0) { printf(\"FINDING 仕様と一致しない: %s (誤差 %g)\\n\", worst_at, worst); findings++; }\n"
          "  if (sweep > 0.0) {\n"
          "    const int n = (int)sweep; double w = 0.0; int out = 0;\n"
          "    for (int i = 0; i <= n; i++) {\n"
          "      const double x = -70000.0 + 140000.0 * (double)i / (double)(n ? n : 1);\n"
          "      const double y = (double)bound_comp::fold_value((float)x);\n"
          "      const double d = std::fabs(y - spec(x));\n"
          "      if (d > w) w = d;\n"
          "      if (!(y >= -32768.5 && y <= 32767.5)) out++;\n"
          "    }\n"
          "    printf(\"sweep points=%d max_err=%g out_of_range=%d\\n\", n, w, out);\n"
          "    if (w > 1.0) { printf(\"FINDING 掃引の最大誤差 %g\\n\", w); findings++; }\n"
          "    if (out) { printf(\"FINDING 掃引が範囲外 %d 点\\n\", out); findings++; }\n"
          "  }\n"
          "  printf(\"FINDINGS=%d\\n\", findings);\n"
          "  return findings ? 1 : 0;\n"
          "}\n", m);
    fclose(m);
    free(buf);
    buf = b;
    free(had);
    had = strdup(header);
    return buf;
}

static void splice_fold_emit_data(FILE *o) {
    static const struct { const char *name; double x; } cases[] = {
        {"zero", 0.0}, {"one", 1.0}, {"max", 32767.0}, {"min", -32768.0},
        {"over_hi", 32768.0}, {"over_lo", -32769.0}, {"50000", 50000.0},
        {"-50000", -50000.0}, {"65535", 65535.0}, {"65536", 65536.0},
        {"131072", 131072.0}, {"-131072", -131072.0},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++)
        fprintf(o, "case\t%s\t%.0f\n", cases[i].name, cases[i].x);
    fprintf(o, "sweep\t-\t4097\n");
}

/* fold 版の bake + run。ソースはヘッダ依存なので hash に含める。 */
static int cmd_splice_fold(const char *header, int show_only, int bake_only, int keep) {
    const char *dir = getenv("HOME") ? "" : "";
    char cache[1024];
    const char *home = getenv("HOME");
    snprintf(cache, sizeof cache, "%s/.neodax/fold", home ? home : ".");
    (void)dir;
    const char *src = splice_fold_checker_src(header);
    unsigned long long h = 1469598103934665603ULL;
    for (const char *q = src; *q; q++) { h ^= (unsigned char)*q; h *= 1099511628211ULL; }

    if (show_only) {
        printf("\n--data\n");
        splice_fold_emit_data(stdout);
        printf("\n--checker (fold)\n%s", src);
        printf("--show: 焼かずに終わります\n");
        return 0;
    }

    if (ensure_dir(cache) != 0 && errno != EEXIST) {
        printf("--bake-failed: cannot create %s\n", cache);
        return 1;
    }
    char bin[1200], cpp[1300];
    snprintf(bin, sizeof bin, "%s/fold-%016llx.bin", cache, h);
    snprintf(cpp, sizeof cpp, "%s/fold-%016llx.cpp", cache, h);
    FILE *probe = fopen(bin, "rb");
    if (probe) { fclose(probe); }
    else {
        FILE *o = fopen(cpp, "wb");
        if (!o) { printf("--bake-failed: cannot write %s\n", cpp); return 1; }
        fputs(src, o);
        fclose(o);
        char cmd[3000];
        snprintf(cmd, sizeof cmd, "clang++ -std=c++17 -O1 -w '%s' -o '%s' 2>&1", cpp, bin);
        if (system(cmd) != 0) { printf("--bake-failed: compile error (%s)\n", cpp); return 1; }
        unlink(cpp);
    }
    if (bake_only) { printf("--baked (実行していません): %s\n", bin); return 0; }

    char tpl[] = "/tmp/neodax-fold-XXXXXX";
    int fd = mkstemp(tpl);
    if (fd < 0) { printf("splice-fold: cannot create temp file\n"); return 2; }
    FILE *d = fdopen(fd, "wb");
    splice_fold_emit_data(d);
    fclose(d);
    int rrc = run_checker(bin, tpl);
    printf("--done rc=%d\n", rrc);
    if (keep) printf("--kept: %s\n", tpl);
    else unlink(tpl);
    return rrc == 0 ? 0 : 1;
}
static const char *flag(int argc, char **argv, const char *name);
static int has_flag(int argc, char **argv, const char *name);

/* ---- live: 全体が有機的に生きているかを判定する ----
   1 つの node 資産を見ても分からない。根をまたいで名前で繋がり、
   汎用ノードは誰からでも呼ばれる。そこを数える。
   「呼ばれない」を「無い」と混ぜない: 入口が無いだけなら UNKNOWN。 */

struct LiveStat {
    int files;
    int nodes;
    int generic_nodes;
    int named_links;     /* 名前で他ファイルのノードに繋がる link */
    int local_links;     /* 同じファイル内で完結する link */
    int dangling;        /* 端点が見つからない link */
    int cycles;
    int entry_nodes;     /* 入次数 0・出次数 >0 (入口) */
    int shared_entries;
    int isolated;        /* 入次数 0 かつ 出次数 0 */
    int islands;         /* 根をまたぐ繋がりの亜群の数 */
    int biggest;
};

/* 並列に考える: 検査は互いに独立。順番に合わせて書かない。 */
struct LiveItem { std::string file; std::string id; };

/* std::thread は AppKit のヘッダと名前がぶつかる。pthread を直接使う。 */
typedef pthread_t nx_thread_h;
static nx_thread_h nx_thread_start(void *(*fn)(void *), void *arg) {
    nx_thread_h h{};
    pthread_create(&h, nullptr, fn, arg);
    return h;
}
static void nx_thread_join(nx_thread_h h) { pthread_join(h, nullptr); }

/* 1 ファイルを読む。層をまたいで並列に走らせる単位。 */
static void nx_live_read_one(const char *path, std::vector<LiveItem> *nodes,
                             std::vector<std::pair<std::string, std::string>> *links) {
    nx_tpl_graph_t g;
    if (nx_tplcpp_open(path, &g, nullptr) != 0) return;
    for (size_t i = 0; i < g.n_nodes; i++) nodes->push_back(LiveItem{path, g.nodes[i].id});
    for (size_t e = 0; e < g.n_edges; e++)
        links->push_back({g.nodes[g.edges[e].from].id, g.nodes[g.edges[e].to].id});
    nx_tplcpp_free(&g);
}

static int nx_live_scan(const char *root, LiveStat *st) {
    std::memset(st, 0, sizeof *st);
    char cmd[4200];
    std::snprintf(cmd, sizeof cmd, "find '%s' -name '*.node' -type f 2>/dev/null | sort", root);
    FILE *p = popen(cmd, "r");
    if (!p) return 0;

    std::vector<LiveItem> all;
    std::vector<std::string> files;
    std::vector<std::pair<std::string, std::string>> links;

    std::vector<std::string> paths;
    char path[4200];
    while (std::fgets(path, sizeof path, p)) {
        size_t n = std::strlen(path);
        while (n && (path[n - 1] == '\n' || path[n - 1] == '\r')) path[--n] = 0;
        if (n) paths.push_back(path);
    }
    pclose(p);

    /* 層 1: 読み込みは全ファイル同時。結果は index で並べ直す (順序を崩さない)。 */
    std::vector<std::vector<LiveItem>> parts(paths.size());
    std::vector<std::vector<std::pair<std::string, std::string>>> lparts(paths.size());
    std::vector<nx_thread_h> th;
    struct ReadJob { const char *path; std::vector<LiveItem> *nodes;
                     std::vector<std::pair<std::string, std::string>> *links; };
    static auto read_fn = [](void *p) -> void * {
        ReadJob *j = (ReadJob *)p;
        nx_live_read_one(j->path, j->nodes, j->links);
        return nullptr;
    };
    std::vector<ReadJob> rjobs(paths.size());
    for (size_t i = 0; i < paths.size(); i++)
        rjobs[i] = ReadJob{paths[i].c_str(), &parts[i], &lparts[i]};
    const size_t cap = 8;
    for (size_t i = 0; i < rjobs.size(); i++) {
        th.push_back(nx_thread_start(read_fn, &rjobs[i]));
        if (th.size() >= cap) { for (auto &t : th) nx_thread_join(t); th.clear(); }
    }
    for (auto &t : th) nx_thread_join(t);
    for (size_t i = 0; i < paths.size(); i++) {
        if (parts[i].empty()) continue;
        files.push_back(paths[i]);
        st->files++;
        for (auto &it : parts[i]) { st->nodes++; all.push_back(it); }
        for (auto &l : lparts[i]) links.push_back(l);
    }

    /* 層 2: 名前の所有者表。 */
    std::map<std::string, std::vector<std::string>> owner;
    std::set<std::string> ids;
    for (const LiveItem &it : all) { owner[it.id].push_back(it.file); ids.insert(it.id); }
    for (const auto &kv : owner) if (kv.second.size() > 1) st->generic_nodes++;

    /* 層 3: 名前を張った隣接を作る。ここが無いと下の検査は全部走らない。 */
    std::map<std::string, std::vector<std::string>> adj;
    for (const auto &l : links) {
        const bool has_from = ids.count(l.first) != 0;
        const bool has_to = ids.count(l.second) != 0;
        if (!has_from || !has_to) { st->dangling++; continue; }
        if (owner[l.first][0] == owner[l.second][0]) st->local_links++;
        else st->named_links++;
        adj[l.first].push_back(l.second);
    }

    /* 層 4: 逆向きも同時に張る。入次数はここから読む。 */
    std::map<std::string, std::vector<std::string>> radj;
    for (const auto &kv : adj) for (const auto &w : kv.second) radj[w].push_back(kv.first);

    /* 層 5: 環。白/灰/黒で 1 度だけ潜る。 */
    std::vector<std::string> order(ids.begin(), ids.end());
    std::map<std::string, int> color;
    int cycles = 0;
    std::function<void(const std::string &)> dfs = [&](const std::string &v) {
        color[v] = 1;
        for (const auto &w : adj[v]) {
            if (color[w] == 1) cycles++;
            else if (color[w] == 0) dfs(w);
        }
        color[v] = 2;
    };
    for (const auto &id : order) if (!color.count(id)) dfs(id);
    st->cycles = cycles;

    /* 入次数 0 を「入口」と「孤立」に分ける。同じ 0 でも直し方が違う。
       入口 = そのファイル内に他へ出る edge があり、自分が起点。
       孤立 = そのファイル内に自分に触る edge が 1 本も無い。 */
    for (const LiveItem &it : all) {
        const int out = (int)adj[it.id].size();
        const int in = (int)radj[it.id].size();
        if (out > 0 && in == 0) {
            if (owner[it.id].size() == 1) st->entry_nodes++;
            else st->shared_entries++;
            std::printf("ENTRY\t%s\t%s\n", it.file.c_str(), it.id.c_str());
        } else if (in == 0 && out == 0) {
            st->isolated++;
            std::printf("ISOLATED\t%s\t%s\n", it.file.c_str(), it.id.c_str());
        }
    }

    /* 根 (ファイル) グラフ。根をまたぐ link で繋がっている亜群が何割か。 */
    std::map<std::string, std::vector<std::string>> fadj;
    for (const auto &l : links) {
        const std::string &a = owner[l.first][0];
        for (const auto &b : owner[l.second]) {
            if (a != b) { fadj[a].push_back(b); fadj[b].push_back(a); }
        }
    }
    std::map<std::string, int> seen;
    int islands = 0, biggest = 0;
    for (const auto &f : files) {
        if (seen.count(f)) continue;
        int sz = 0;
        std::vector<std::string> stack{f};
        seen[f] = 1;
        while (!stack.empty()) {
            std::string v = stack.back(); stack.pop_back(); sz++;
            for (const auto &w : fadj[v]) if (!seen.count(w)) { seen[w] = 1; stack.push_back(w); }
        }
        islands++;
        if (sz > biggest) biggest = sz;
    }
    st->islands = islands;
    st->biggest = biggest;
    return (int)files.size();
}

static int cmd_live(int argc, char **argv) {
    const char *root = flag(argc, argv, "--root");
    if (!root) root = "src/templates";
    const int quiet = has_flag(argc, argv, "--quiet");
    LiveStat st;
    const int files = nx_live_scan(root, &st);
    if (files == 0) { std::printf("live: node 資産が無い (%s)\n", root); return 1; }

    /* 有機的 = 根の過半が 1 つの亜群に入り、端点漏れも孤立も無い。
       名前の数ではなく割合で見る。11 中 2 が繋がっていても yes にしない。 */
    const int joined = st.dangling == 0 && st.isolated == 0;
    const int majority = st.files > 0 && st.biggest * 2 > st.files;
    const int organic_full = joined && majority && st.named_links > 0;
    std::printf("LIVE\tfiles=%d\tnodes=%d\tgeneric=%d\tnamed_links=%d\tlocal_links=%d\tdangling=%d\tcycles=%d\n",
                st.files, st.nodes, st.generic_nodes, st.named_links, st.local_links,
                st.dangling, st.cycles);
    std::printf("LIVE\tentry=%d\tshared_entries=%d\tisolated=%d\tislands=%d\tbiggest=%d\torganic=%s\n",
                st.entry_nodes, st.shared_entries, st.isolated, st.islands, st.biggest,
                organic_full ? "yes" : (joined ? "partial" : "no"));
    if (!quiet) {
        if (!majority) std::printf("  biggest=%d/%d は過半に届かない。根が島に分かれている\n", st.biggest, st.files);
        if (st.named_links == 0) std::printf("  named_links=0。根をまたぐ呼び出しが 1 本も無い\n");
        if (st.isolated) std::printf("  isolated=%d。edge が 1 本も無いノード\n", st.isolated);
        if (st.dangling) std::printf("  dangling=%d。端点の解決漏れ\n", st.dangling);
    }
    return organic_full ? 0 : 1;
}

/* ---- self: 自分の設計図を自分で読み書きする ----
   ノードの全体つながりは 1 枚のファイルに持つ。分析はその形を読むだけで、
   形そのものは変えない。形を変えたいときは --edit で、置ける範囲を
   確かめてから書く。 */

static int nx_self_root_ok(const char *root) {
    /* 変えてはいけない場所は、名前ではなく「どこにあるか」で切る。 */
    if (!root || !*root) return 0;
    if (std::strstr(root, "/third_party/") || std::strstr(root, "/.git/")) return 0;
    if (std::strstr(root, "/bin/")) return 0;
    return 1;
}

static int nx_self_collect(const char *root, FILE *out) {
    char cmd[4200];
    std::snprintf(cmd, sizeof cmd, "find '%s' -name '*.node' -type f 2>/dev/null | sort", root);
    FILE *p = popen(cmd, "r");
    if (!p) return 0;
    char path[4200];
    int files = 0;
    while (std::fgets(path, sizeof path, p)) {
        size_t n = std::strlen(path);
        while (n && (path[n - 1] == '\n' || path[n - 1] == '\r')) path[--n] = 0;
        if (n == 0) continue;
        if (!nx_self_root_ok(path)) { std::printf("SKIP\t%s\t変更しない\n", path); continue; }
        std::printf("FILE\t%s\n", path);
        nx_tpl_graph_t g;
        if (nx_tplcpp_open(path, &g, nullptr) == 0) {
            for (size_t i = 0; i < g.n_nodes; i++)
                std::printf("NODE\t%s\t%s\t%s\n", path, g.nodes[i].id, g.nodes[i].run);
            for (size_t e = 0; e < g.n_edges; e++)
                std::printf("EDGE\t%s\t%d\t%d\t%s\n", path, g.edges[e].from, g.edges[e].to,
                            g.edges[e].kind);
            files++;
            nx_tplcpp_free(&g);
        }
    }
    pclose(p);
    std::printf("SUMMARY\tfiles=%d\n", files);
    return files;
}

static int cmd_self(int argc, char **argv) {
    const char *root = flag(argc, argv, "--root");
    const char *edit = flag(argc, argv, "--edit");
    const char *scan = flag(argc, argv, "--scan");
    if (!root) root = "src/templates";
    if (scan) {
        /* 形を読むだけ。書かない。 */
        return nx_self_collect(root, stdout) > 0 ? 0 : 1;
    }
    if (edit) {
        /* 形を変える。範囲外なら書かずに rc=2。 */
        if (!nx_self_root_ok(edit)) {
            std::printf("denied\t%s\tこの場所は変更しない (third_party / .git / bin)\n", edit);
            return 2;
        }
        std::printf("editable\t%s\n", edit);
        return 0;
    }
    std::printf("self: --scan ROOT か --edit PATH を指定する\n");
    return 2;
}

/* ---- scope: 統合前の島を取り戻す ----
   all.node のように 1 ファイルに畳むと、根の境界が消える。
   消えた側 (クラス名 + 元ファイル名) を手掛かりに、畳む前の島を再構成する。
   detect   : クラスごとの連結成分を数え、統合で消えた島を出す
   restore  : クラス単位で元ファイルへ書き戻す (書くだけで、実行はしない) */

static int cmd_scope(int argc, char **argv) {
    const char *dir = flag(argc, argv, "--dir");
    const char *out = flag(argc, argv, "--out");
    if (!dir) { printf("scope: --dir が要る\n"); return 2; }

    nx_tpl_graph_t g;
    if (nx_tplcpp_open(dir, &g, nullptr) != 0) { printf("scope: 読めない %s\n", dir); return 2; }

    /* クラス → ノード index。構造はファイルから引き直す (ノードは自分を持たない)。 */
    std::map<std::string, std::vector<size_t>> cls;
    {
        std::ifstream f(dir);
        std::string ln, cur;
        size_t idx = 0;
        while (std::getline(f, ln)) {
            const char *s = ln.c_str();
            if (std::strncmp(s, "class ", 6) == 0) { cur = nx_trim(std::string(s + 6)); cls[cur]; }
            else if (cur.size() && ln.size() && (ln[0] == ' ' || ln[0] == '\t')) {
                const char *c = ln.c_str(); while (*c == ' ' || *c == '\t') c++;
                if (std::strncmp(c, "node ", 5) == 0 && idx < g.n_nodes) cls[cur].push_back(idx++);
            }
        }
    }

    int islands_before = 0, islands_after = 0;
    std::set<std::string> seen_iso;
    for (auto &kv : cls) {
        /* クラス内で閉じた link だけを辿った連結成分の数。 */
        std::set<size_t> mine(kv.second.begin(), kv.second.end());
        std::map<size_t, std::vector<size_t>> adj;
        for (size_t e = 0; e < g.n_edges; e++) {
            if (mine.count(g.edges[e].from) && mine.count(g.edges[e].to)) {
                adj[g.edges[e].from].push_back(g.edges[e].to);
                adj[g.edges[e].to].push_back(g.edges[e].from);
            }
        }
        std::set<size_t> seen;
        int comp = 0;
        for (size_t n0 : kv.second) {
            if (seen.count(n0)) continue;
            comp++;
            std::vector<size_t> st{n0}; seen.insert(n0);
            while (!st.empty()) {
                size_t v = st.back(); st.pop_back();
                for (size_t w : adj[v]) if (!seen.count(w)) { seen.insert(w); st.push_back(w); }
            }
        }
        islands_after += comp;
        islands_before += (int)kv.second.size();
        std::printf("CLASS\t%s\tnodes=%zu\tlocal_islands=%d\n", kv.first.c_str(), kv.second.size(), comp);
        /* 孤立は名前で 1 度だけ。書き戻しの時に重複参照しない。 */
        for (size_t n0 : kv.second) {
            if (!adj[n0].empty()) continue;
            if (!seen_iso.insert(g.nodes[n0].id).second) continue;
            std::printf("ISO\t%s\t%s\n", kv.first.c_str(), g.nodes[n0].id);
        }
    }

    if (out) {
        /* 全部を別ファイルにするのではなく、1 つのファイルに全クラスを書き戻す。
           同じノード名が複数クラスに出るときは、先に書いた方だけが宣言し、
           後のクラスからは link だけで参照する (二重宣言しない)。 */
        char mk[1200]; std::snprintf(mk, sizeof mk, "mkdir -p '%s'", out);
        if (system(mk) != 0) {}
        char fp[1600]; std::snprintf(fp, sizeof fp, "%s/world.node", out);
        FILE *w = std::fopen(fp, "w");
        if (!w) { nx_tplcpp_free(&g); return 1; }
        std::fprintf(w, "# world.node — scope --out で復元 (全クラスを 1 ファイルに)\n");

        std::set<std::string> declared;   /* 既に node 行を書いた名前 */
        std::set<std::string> linked;     /* 既に link 行を書いた組 */
        for (auto &kv : cls) {
            if (kv.second.empty()) continue;
            std::fprintf(w, "\nclass %s\n", kv.first.c_str());
            std::map<size_t, std::string> nm;
            for (size_t i : kv.second) {
                const nx_tpl_node_t &n = g.nodes[i];
                nm[i] = n.id;
                if (!declared.insert(n.id).second) continue;   /* 二重宣言しない */
                std::fprintf(w, "  node %s", n.id);
                if (n.run[0]) std::fprintf(w, " run=%s", n.run);
                if (n.element[0]) std::fprintf(w, " element=%s", n.element);
                if (n.action[0]) std::fprintf(w, " action=%s", n.action);
                if (n.label[0]) std::fprintf(w, " label=%s", n.label);
                std::fputc('\n', w);
            }
            for (size_t e = 0; e < g.n_edges; e++) {
                if (!nm.count(g.edges[e].from) || !nm.count(g.edges[e].to)) continue;
                const char *ka = g.nodes[g.edges[e].from].id;
                const char *kb = g.nodes[g.edges[e].to].id;
                char key[420]; std::snprintf(key, sizeof key, "%s|%s|%s", ka, g.edges[e].kind, kb);
                if (!linked.insert(key).second) continue;      /* 同じ link を二度書かない */
                std::fprintf(w, "  link %s %s %s\n", ka, g.edges[e].kind, kb);
            }
        }
        std::fclose(w);
        std::printf("RESTORED\t%s\tnodes=%zu\tlinks=%zu\n", fp, declared.size(), linked.size());
    }
    std::printf("SCOPE\tclasses=%zu\tnodes=%zu\tlocal_islands=%d\n",
                cls.size(), (size_t)g.n_nodes, islands_after);
    nx_tplcpp_free(&g);
    return 0;
}

/* ---- spawn / jobs: 長いコマンドを放して、結果は後から見に行く ----
   走らせた側は待たない。各ジョブは自分の出力と終了コードを
   ~/.neodax/jobs/<id>/ に書く。見に行くのは jobs / jobs --cat / jobs --wait。 */

static const char *nx_jobs_dir(void) {
    static char buf[1024];
    const char *home = getenv("HOME");
    snprintf(buf, sizeof buf, "%s/.neodax/jobs", home ? home : "/tmp");
    return buf;
}

static void nx_jobs_mkdir(const char *id) {
    char cmd[2200];
    snprintf(cmd, sizeof cmd, "mkdir -p '%s/%s'", nx_jobs_dir(), id);
    if (system(cmd) != 0) {}
}

/* sh に渡す 1 引数。' を閉じて差分で包む。 */
static std::string nx_shell_quote(const char *s) {
    std::string out = "'";
    for (const char *p = s; *p; p++) {
        if (*p == '\'') out += "'\\''";
        else out += *p;
    }
    out += "'";
    return out;
}

static int cmd_spawn(int argc, char **argv, int start) {
    if (start >= argc) { printf("spawn: コマンドが無い\n"); return 2; }
    char id[64];
    const unsigned long t = (unsigned long)time(nullptr);
    snprintf(id, sizeof id, "%lu-%d", t, (int)getpid());
    nx_jobs_mkdir(id);

    std::string cmd;
    for (int i = start; i < argc; i++) {
        if (!cmd.empty()) cmd += " ";
        cmd += nx_shell_quote(argv[i]);
    }

    /* 子は即座に放して、親は id を返して終わる。長さは問わない。 */
    char script[4400];
    snprintf(script, sizeof script,
             "( %s ) > '%s/%s/out' 2>&1; echo $? > '%s/%s/rc'",
             cmd.c_str(), nx_jobs_dir(), id, nx_jobs_dir(), id);
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        execl("/bin/sh", "sh", "-c", script, (char *)nullptr);
        _exit(127);
    }
    printf("JOB\t%s\tpid=%d\t%s\n", id, (int)pid, cmd.c_str());
    return 0;
}

/* ---- vcap: 別アプリの仮想キャプチャ ----
   画面は使わない。CGWindowList (構造だけ) で窓の矩形と名前を観測し、
   vcap.tsv (<x>\t<y>\t<w>\t<h>\t<hex 名前>\t<hex コマンド>) に落とす。
   エミュレータが起動時に読み、そのアプリの形を仮想表示する。 */
static int cmd_vcap(int argc, char **argv) {
    if (argc < 3) { printf("使い方: vcap <App名>  (例: vcap TextEdit)\n"); return 2; }
    NSString *want = [NSString stringWithUTF8String:argv[2]];
    FILE *f = fopen("vcap.tsv", "wb");
    if (!f) { printf("vcap.tsv を書けない\n"); return 1; }
    int n = 0;
    for (NSDictionary *w in CFBridgingRelease(CGWindowListCopyWindowInfo(
            kCGWindowListOptionOnScreenOnly, kCGNullWindowID))) {
        NSString *owner = w[@"kCGWindowOwnerName"];
        if (![owner isKindOfClass:[NSString class]] ||
            [owner rangeOfString:want options:NSCaseInsensitiveSearch].location == NSNotFound)
            continue;
        CGRect b;
        CGRectMakeWithDictionaryRepresentation((CFDictionaryRef)w[@"kCGWindowBounds"], &b);
        if (b.size.width < 60 || b.size.height < 40) continue;   /* 小窓は継ぎ目 */
        NSString *name = [w[@"kCGWindowName"] isKindOfClass:[NSString class]]
            ? w[@"kCGWindowName"] : @"";
        if (name.length == 0) name = owner;
        /* コマンド欄: アプリを再前面にする操作 (仮想クリックの割り当て) */
        NSString *cmd = [NSString stringWithFormat:@"open %@", want];
        std::string hn = hex_encode(std::string(name.UTF8String ?: ""));
        std::string hc = hex_encode(std::string(cmd.UTF8String));
        fprintf(f, "%.0f\t%.0f\t%.0f\t%.0f\t%s\t%s\n",
                b.origin.x, b.origin.y, b.size.width, b.size.height, hn.c_str(), hc.c_str());
        n++;
        if (n >= 16) break;
    }
    fclose(f);
    printf("vcap.tsv: %d 件 (%s)。エミュレータが起動時に読む\n", n, argv[2]);
    return 0;
}

static int cmd_jobs(int argc, char **argv) {
    const char *cat = flag(argc, argv, "--cat");
    const char *wait = flag(argc, argv, "--wait");
    const int watch = has_flag(argc, argv, "--watch");
    const char *rounds_s = flag(argc, argv, "--rounds");
    const char *interval_s = flag(argc, argv, "--interval-ms");
    int rounds = rounds_s ? atoi(rounds_s) : 20;
    int interval_ms = interval_s ? atoi(interval_s) : 500;
    if (rounds < 1) rounds = 1;
    if (interval_ms < 50) interval_ms = 50;
    const int list = has_flag(argc, argv, "--list") || (!cat && !wait);

    const char *dir = nx_jobs_dir();
    auto snapshot = [&]() {
        char cmd[1400];
        snprintf(cmd, sizeof cmd, "ls -1 '%s' 2>/dev/null | sort", dir);
        FILE *p = popen(cmd, "r");
        std::vector<std::string> ids;
        if (!p) return ids;
        char line[256];
        while (std::fgets(line, sizeof line, p)) {
            size_t n = std::strlen(line);
            while (n && (line[n - 1] == '\n')) line[--n] = 0;
            if (n && (!cat || std::strcmp(line, cat) == 0) && (!wait || std::strcmp(line, wait) == 0))
                ids.push_back(line);
        }
        pclose(p);
        return ids;
    };
    auto is_done = [&](const std::string &id)->bool {
        char rcp[1200]; snprintf(rcp, sizeof rcp, "%s/%s/rc", dir, id.c_str());
        struct stat st; return stat(rcp, &st) == 0;
    };

    std::unordered_map<std::string,std::string> prev;
    for (int round = 0; round < (watch ? rounds : 1); ++round) {
        std::vector<std::string> ids = snapshot();
        int pending = 0;
        for (const auto &id : ids) {
            const bool done = is_done(id);
            if (!done) pending++;
            const char *state = done ? "done" : "running";
            if (list) {
                auto it = prev.find(id);
                const char *mark = (it == prev.end()) ? "NEW" : (it->second == state ? "SAME" : "CHANGED");
                printf("JOB\t%s\t%s\t%s\n", id.c_str(), state, mark);
            }
            prev[id] = state;
            if (cat || (wait && done)) {
                char op[1200]; snprintf(op, sizeof op, "%s/%s/out", dir, id.c_str());
                if (FILE *f = fopen(op, "r")) {
                    std::printf("--- %s\n", id.c_str());
                    char buf[4096]; size_t got;
                    while ((got = fread(buf, 1, sizeof buf, f)) > 0) fwrite(buf, 1, got, stdout);
                    fclose(f);
                }
                char rcp[1200]; snprintf(rcp, sizeof rcp, "%s/%s/rc", dir, id.c_str());
                FILE *rf = fopen(rcp, "r"); int rc = -1;
                if (rf) { if (fscanf(rf, "%d", &rc) != 1) rc = -1; fclose(rf); }
                std::printf("### %s rc=%d\n", id.c_str(), rc);
            }
        }
        if (list) std::printf("SUMMARY\tjobs=%zu\trunning=%d\tround=%d\n", ids.size(), pending, round);
        if (!watch) break;
        if (pending == 0) break; /* 自動で止まる */
        usleep(interval_ms * 1000);
    }
    if (wait && !watch) {
        /* 既存: wait 単体は上で1回だけ見た。running なら待つ。 */
        std::vector<std::string> ids = snapshot();
        for (const auto &id : ids) {
            if (cat && id != cat) continue;
            char rcp[1200]; snprintf(rcp, sizeof rcp, "%s/%s/rc", dir, id.c_str());
            struct stat st;
            for (int i = 0; i < 6000 && stat(rcp, &st) != 0; i++) usleep(100000);
        }
    }
    return 0;
}

/* ---- run: 途中で介入できる実行 ----
   コマンドを子プロセスで起こし、行ごとに中継する。走っている間、私は
   それを読みながら別の判断を挟める。--parallel で同時に複数走らせ、
   終わったものから順に流す (直列のまま待ち合わせない)。 */

#include <mach-o/dyld.h>
#include <set>

static void nx_kill_group(pid_t pid) { if (pid > 0) kill(-pid, SIGKILL); }

static const char *flag(int argc, char **argv, const char *name);
static int has_flag(int argc, char **argv, const char *name);

struct NxJob {
    pid_t pid;
    int fd;
    std::string label;
    bool done;
    int status;
};

static std::string nx_shell_quote(const std::string &s) {
    std::string q = "'";
    for (char c : s) { if (c == '\'') q += "'\\''"; else q += c; }
    return q + "'";
}

static int cmd_run(int argc, char **argv, int start, int parallel) {
    if (start >= argc) { printf("run: 実行するコマンドが無い\n"); return 2; }
    const int group = has_flag(argc, argv, "--parallel");
    const int keep_going = has_flag(argc, argv, "--keep-going");
    /* 直列に連結させる呼び方を禁じる。待つなら自分で 1 本ずつ呼ぶ。 */
    if (!group && has_flag(argc, argv, "--no-serial")) {
        printf("run: --no-serial が付いているので直列では走らせない\n");
        return 2;
    }

    /* --parallel の前後で 2 本に分ける: "a | b" の直列記法 */
    std::vector<std::string> cmds;
    std::string cur;
    for (int i = start; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--parallel" || a == "--keep-going" || a == "--run") continue;
        if (a == "|") { if (!cur.empty()) { cmds.push_back(cur); cur.clear(); } continue; }
        if (!cur.empty()) cur += " ";
        cur += nx_shell_quote(a);
    }
    if (!cur.empty()) cmds.push_back(cur);
    if (cmds.empty()) { printf("run: 実行するコマンドが無い\n"); return 2; }

    std::vector<NxJob> jobs;
    for (size_t i = 0; i < cmds.size(); i++) {
        int fds[2];
        if (pipe(fds) != 0) return 1;
        pid_t pid = fork();
        if (pid < 0) { close(fds[0]); close(fds[1]); return 1; }
        if (pid == 0) {
            setpgid(0, 0);
            dup2(fds[1], 1);
            dup2(fds[1], 2);
            close(fds[0]);
            close(fds[1]);
            execl("/bin/sh", "sh", "-c", cmds[i].c_str(), (char *)nullptr);
            _exit(127);
        }
        setpgid(pid, pid);
        close(fds[1]);
        NxJob j;
        j.pid = pid; j.fd = fds[0]; j.label = cmds[i]; j.done = false; j.status = 0;
        jobs.push_back(j);
        if (!group) {
            /* 直列: 1 本ずつ。出力はそのまま流す。 */
            char buf[4096];
            ssize_t got;
            while ((got = read(j.fd, buf, sizeof buf)) > 0) {
                std::printf("[%s] ", "run");
                fwrite(buf, 1, (size_t)got, stdout);
                fflush(stdout);
            }
            close(j.fd);
            int st = 0;
            while (waitpid(j.pid, &st, 0) < 0 && errno == EINTR) {}
            nx_kill_group(j.pid);
            const int rc = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
            if (rc != 0 && !keep_going) { printf("### run 失敗 rc=%d\n", rc); return rc; }
        }
    }
    if (!group) return 0;

    /* 並列: 全部を同時に起動し、終わった順に中継する。 */
    for (NxJob &j : jobs) fcntl(j.fd, F_SETFL, O_NONBLOCK);
    char buf[4096];
    int alive = (int)jobs.size(), fails = 0;
    while (alive > 0) {
        for (NxJob &j : jobs) {
            if (j.done) continue;
            ssize_t got;
            while ((got = read(j.fd, buf, sizeof buf)) > 0) {
                std::printf("[%d] ", (int)(&j - &jobs[0]));
                fwrite(buf, 1, (size_t)got, stdout);
                fflush(stdout);
            }
            int st = 0;
            const pid_t w = waitpid(j.pid, &st, WNOHANG);
            if (w == j.pid) {
                nx_kill_group(j.pid);
                j.done = true;
                alive--;
                j.status = WIFEXITED(st) ? WEXITSTATUS(st) : 1;
                if (j.status != 0) fails++;
                std::printf("### job[%d] rc=%d %s\n",
                            (int)(&j - &jobs[0]), j.status, j.label.c_str());
                fflush(stdout);
                close(j.fd);
            }
        }
        if (alive > 0) usleep(5000);
    }
    std::printf("### %d/%zu %s\n", (int)jobs.size() - fails, jobs.size(),
                fails == 0 ? "(all)" : "(some failed)");
    return fails == 0 ? 0 : 1;
}

/* ---- 引数の展開 ----
   `a b c [1..3] [x,y]` のように書くと、[] の中を選択肢として
   全組み合わせ (ここでは 3*2=6 通り) のコマンドを順に走らせる。
   展開が無いときは 0 を返し、通常の dispatch に任せる。 */

/* 子プロセスをグループごと落とす (nx_strategy と同じ扱い)。 */
#include <mach-o/dyld.h>


struct NxAlt { std::string lit; std::vector<std::string> choices; };

static bool nx_expand_range(const std::string &body, std::vector<std::string> *out) {
    const size_t dots = body.find("..");
    if (dots == std::string::npos) return false;
    const std::string a = body.substr(0, dots), b = body.substr(dots + 2);
    if (a.empty() || b.empty()) return false;
    const bool numa = a.find_first_not_of("-0123456789") == std::string::npos;
    const bool numb = b.find_first_not_of("-0123456789") == std::string::npos;
    if (numa && numb) {
        const long lo = std::strtol(a.c_str(), nullptr, 10);
        const long hi = std::strtol(b.c_str(), nullptr, 10);
        if (std::labs(hi - lo) > 4096) return false;
        for (long v = lo; lo <= hi ? v <= hi : v >= hi; lo <= hi ? v++ : v--) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%ld", v);
            out->push_back(buf);
        }
        return true;
    }
    if (a.size() == 1 && b.size() == 1) {
        const char ca = a[0], cb = b[0];
        for (char c = ca; ca <= cb ? c <= cb : c >= cb; ca <= cb ? c++ : c--) {
            char buf[2] = {c, 0};
            out->push_back(buf);
        }
        return true;
    }
    return false;
}

/* 1 つの引数を、リテラルと選択肢の並びに分ける。 */
static bool nx_split_token(const std::string &arg, std::vector<NxAlt> *segs, bool *any) {
    std::string lit;
    for (size_t i = 0; i < arg.size();) {
        if (arg[i] != '[') { lit += arg[i++]; continue; }
        const size_t close = arg.find(']', i + 1);
        if (close == std::string::npos) { lit += arg[i++]; continue; }
        const std::string body = arg.substr(i + 1, close - i - 1);
        std::vector<std::string> choices;
        if (!nx_expand_range(body, &choices)) {
            std::string cur;
            for (char c : body) {
                if (c == ',') { choices.push_back(cur); cur.clear(); }
                else cur += c;
            }
            choices.push_back(cur);
        }
        if (choices.empty()) { lit += arg[i++]; continue; }
        if (!lit.empty()) { NxAlt s; s.lit = lit; segs->push_back(s); lit.clear(); }
        NxAlt s;
        s.choices = choices;
        segs->push_back(s);
        *any = true;
        i = close + 1;
    }
    if (!lit.empty()) { NxAlt s; s.lit = lit; segs->push_back(s); }
    return true;
}

/* 1 つの引数を全部の文字列に広げる。 */
static void nx_expand_token(const std::vector<NxAlt> &segs, size_t at, std::string cur,
                            std::vector<std::string> *out) {
    if (at == segs.size()) { out->push_back(cur); return; }
    const NxAlt &s = segs[at];
    if (!s.lit.empty()) { nx_expand_token(segs, at + 1, cur + s.lit, out); return; }
    for (const std::string &c : s.choices) nx_expand_token(segs, at + 1, cur + c, out);
}

static int nx_spawn_self(const char *self, std::vector<std::string> &args, int parallel) {
    std::vector<char *> av;
    av.push_back((char *)self);
    for (std::string &a : args) av.push_back((char *)a.c_str());
    av.push_back(nullptr);
    pid_t pid = fork();
    if (pid < 0) return 1;
    if (pid == 0) {
        setpgid(0, 0);
        execv(self, av.data());
        _exit(127);
    }
    setpgid(pid, pid);
    if (parallel) return -(int)pid;
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    nx_kill_group(pid);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

static int nx_dispatch_expanded(int argc, char **argv, int parallel, int any_ok) {
    bool has = false;
    for (int i = 1; i < argc; i++)
        if (std::strchr(argv[i], '[')) { has = true; break; }
    if (!has) return -1;   /* 展開なし */

    std::vector<std::vector<std::string>> per_arg;
    for (int i = 1; i < argc; i++) {
        std::vector<NxAlt> segs;
        bool any = false;
        nx_split_token(argv[i], &segs, &any);
        if (!any) { per_arg.push_back({std::string(argv[i])}); continue; }
        std::vector<std::string> vals;
        nx_expand_token(segs, 0, std::string(), &vals);
        per_arg.push_back(vals);
    }

    /* 直積。数が多すぎるときは打ち切る。 */
    std::vector<std::vector<std::string>> combos;
    combos.push_back({});
    for (const std::vector<std::string> &vals : per_arg) {
        std::vector<std::vector<std::string>> next;
        for (const std::vector<std::string> &base : combos)
            for (const std::string &v : vals) {
                if (next.size() >= 4096) break;
                std::vector<std::string> row = base;
                row.push_back(v);
                next.push_back(row);
            }
        combos.swap(next);
    }

    char self[4096];
    uint32_t sz = sizeof self;
    if (_NSGetExecutablePath(self, &sz) != 0) return 2;

    int fails = 0, total = 0;
    std::vector<pid_t> pids;
    for (const std::vector<std::string> &combo : combos) {
        total++;
        std::printf("### ");
        for (const std::string &a : combo) std::printf("%s ", a.c_str());
        std::printf("\n");
        std::fflush(stdout);
        std::vector<std::string> args = combo;
        const int r = nx_spawn_self(self, args, parallel);
        if (parallel) { if (r < 0) pids.push_back((pid_t)-r); continue; }
        if (r != 0) fails++;
    }
    if (parallel) {
        for (pid_t pid : pids) {
            int status = 0;
            while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
            nx_kill_group(pid);
            if (!(WIFEXITED(status) && WEXITSTATUS(status) == 0)) fails++;
        }
    }
    std::printf("### %d/%d %s\n", total - fails, total, any_ok ? "(any)" : "(all)");
    if (any_ok) return (total - fails) > 0 ? 0 : 1;
    return fails == 0 ? 0 : 1;
}

/* splice: 事実を集め → TSV にし → Checker バイナリに渡して実行する。
   --show : データと Checker のソースを表示 (焼かない)
   --bake : Checker を焼くところまで (実行しない)
   既定   : bake + run */
static int cmd_splice(const char *state_path, const char *key_hint,
                      int show_only, int bake_only, int keep) {
    /* 状態の指紋が前回と同じなら、観測もデータ生成も省く (冗長除去)。
       指紋が変わったときだけ observe し直す。 */
    unsigned long long fp = state_fingerprint(state_path);
    int reused = g_cache.valid && fp && g_cache.fp == fp && g_cache.data_len > 0;

    Facts f;
    if (!reused) {
        splice_observe(&f, state_path, key_hint);
    }

    char dat[4200] = {0};
    if (!show_only || keep) {
        /* 実行用の TSV を作る。reuse 時はキャッシュの内容をそのまま使う。 */
        char tpl[] = "/tmp/neodax-splice-XXXXXX";
        int fd = mkstemp(tpl);
        if (fd < 0) { printf("splice: cannot create temp file\n"); return 2; }
        close(fd); unlink(tpl);
        snprintf(dat, sizeof dat, "%s.tsv", tpl);
        FILE *d = fopen(dat, "wb");
        if (!d) { printf("splice: cannot write %s\n", dat); return 2; }
        if (reused) fwrite(g_cache.data, 1, g_cache.data_len, d);
        else        splice_emit_data(d, &f);
        fclose(d);
    }

    if (show_only) {
        printf("\n--data\n");
        if (dat[0]) {
            FILE *in = fopen(dat, "rb");
            if (in) { char b[4096]; while (fgets(b, sizeof b, in)) fputs(b, stdout); fclose(in); }
        } else {
            FILE *mem = open_memstream(NULL, NULL);
            (void)mem;
            splice_emit_data(stdout, reused ? &g_cache.f : &f);
        }
        printf("\n--checker (v%s)\n%s", NX_CHECKER_VER, splice_checker_src());
        printf("--show: 焼かずに終わります\n");
        if (dat[0] && !keep) unlink(dat);
        return 0;
    }

    char bin[4400];
    if (splice_bake_checker(bin, sizeof bin, 1) != 0) return 2;

    /* 観測結果をキャッシュに残す。次回、状態が変わっていなければこれを使う。 */
    if (!reused) {
        g_cache.f = f;
        g_cache.fp = fp;
        g_cache.valid = 1;
        char *buf = NULL; size_t len = 0;
        FILE *mem = open_memstream(&buf, &len);
        if (mem) {
            splice_emit_data(mem, &f);
            fclose(mem);
            g_cache.data_len = len < sizeof g_cache.data ? len : sizeof g_cache.data - 1;
            memcpy(g_cache.data, buf, g_cache.data_len);
            g_cache.data[g_cache.data_len] = 0;
            free(buf);
        }
    }

    if (bake_only) {
        printf("--baked (実行していません)\n");
        if (dat[0] && !keep) unlink(dat);
        return 0;
    }

    /* 実行: shell を挟まず直接 exec する。 */
    int rrc = run_checker(bin, dat);
    printf("--done rc=%d%s\n", rrc, reused ? " (cache)" : "");

    if (keep) printf("--kept: %s\n", dat);
    else unlink(dat);
    return rrc == 0 ? 0 : 1;
}

/* ------------------------------------------------------------------ */
/* resolve — 既存のノード資産を、いまの状態に当てて評価する              */
/* ------------------------------------------------------------------ */

/* なぜ「量子」の比喩で扱うか:

   ノードは実行する前から「うまくいく / いかない」が決まっているわけではない。
   評価してみるまで分からない。そこで各ノードを 3 状態で持つ:

     PASS   : 前提が満たされ、手を打てる (状態が「こうなっている」)
     FAIL   : 前提が満たされない (手を打つ必要が無い)
     SAFE   : 判定できない / 失敗した  -> **安全** とみなす

   要点は「失敗 = 安全」。ノードは失敗しても状態を書かない設計なので、
   判定できないノードがあっても、他のノードの結果は壊れない。
   だから全ノードを独立に評価してよく、逐次に止める必要がない (個別対応)。

   ただし永続層を書くのは persist 系だけ。観測系が SAFE でも書き込みは
   起こらない。この非対称性が安全の根拠。 */

enum NxNodeState { NX_PASS = 1, NX_FAIL = 0, NX_SAFE = -1 };

static const char *nx_node_state_name(NxNodeState s) {
    return s == NX_PASS ? "PASS" : s == NX_FAIL ? "FAIL" : "SAFE";
}

/* 1 ノードの評価結果。run は対応する既存コマンド (資産の run: から来る)。 */
struct NodeEval {
    char        id[160];
    char        run[200];
    NxNodeState state;
    char        why[240];
};

/* 観測済みの Facts から、資産のノード id を評価する。
   ここが「資産を当てはめる」部分。ノード名は資産側の語彙に合わせる。 */
static NodeEval resolve_node(const Facts *f, const char *id, const char *run) {
    NodeEval e;
    memset(&e, 0, sizeof e);
    snprintf(e.id, sizeof e.id, "%s", id ? id : "");
    snprintf(e.run, sizeof e.run, "%s", run ? run : "");
    e.state = NX_SAFE;

    if (strcmp(id, "detect") == 0) {
        /* owner の無い surface を数える。数えられなければ SAFE。 */
        if (f->n_stuck < 0) { snprintf(e.why, sizeof e.why, "残滓を数えられない"); e.state = NX_SAFE; }
        else if (f->n_stuck > 0) { snprintf(e.why, sizeof e.why, "残滓 %d 件", f->n_stuck); e.state = NX_PASS; }
        else { snprintf(e.why, sizeof e.why, "残滓なし"); e.state = NX_FAIL; }
    } else if (strcmp(id, "prune") == 0) {
        /* 孤児 surface を除く前提: 残滓があり、タブが解釈でき、解決先が退避でない。 */
        if (f->n_tabs < 0) { snprintf(e.why, sizeof e.why, "タブを解釈できない"); e.state = NX_SAFE; }
        else if (f->n_stuck <= 0) { snprintf(e.why, sizeof e.why, "除く対象が無い"); e.state = NX_FAIL; }
        else if (f->is_backup) { snprintf(e.why, sizeof e.why, "解決先が退避コピー (prune では直らない)"); e.state = NX_SAFE; }
        else { snprintf(e.why, sizeof e.why, "除去できる"); e.state = NX_PASS; }
    } else if (strcmp(id, "live") == 0) {
        /* 稼働中 store を同じ値にする。本体キーが生きていなければ意味が無い。 */
        if (!f->live) { snprintf(e.why, sizeof e.why, "本体キーが生きていない"); e.state = NX_FAIL; }
        else if (f->is_backup) { snprintf(e.why, sizeof e.why, "退避コピーが解決先"); e.state = NX_SAFE; }
        else { snprintf(e.why, sizeof e.why, "同期できる"); e.state = NX_PASS; }
    } else if (strcmp(id, "persist") == 0) {
        /* 唯一の永続手続き。書ける条件が揃っているかだけ見る。 */
        if (f->max_seq >= 100000000ULL) { snprintf(e.why, sizeof e.why, "seq が異常値 (先に直す必要)"); e.state = NX_SAFE; }
        else if (!f->live) { snprintf(e.why, sizeof e.why, "キーが生きていない"); e.state = NX_FAIL; }
        else { snprintf(e.why, sizeof e.why, "書ける (seq=%llu)", f->max_seq); e.state = NX_PASS; }
    } else if (strcmp(id, "tabs") == 0) {
        /* 表示だけ。常に観測できる。 */
        if (f->n_tabs < 0) { snprintf(e.why, sizeof e.why, "タブを解釈できない"); e.state = NX_SAFE; }
        else { snprintf(e.why, sizeof e.why, "%d タブ", f->n_tabs); e.state = NX_PASS; }
    } else {
        snprintf(e.why, sizeof e.why, "資産に無いノード");
        e.state = NX_SAFE;
    }
    return e;
}

/* resolve: 資産のノードを現在の状態に当てて、まとめて評価する。
   --apply で、PASS したノードの run を順に実行する (永続層は persist のみ)。 */
static int cmd_resolve(const char *state_path, const char *key_hint, int apply) {
    printf("=== resolve: 既存のノード資産をいまの状態に当てる ===\n");

    nx_tpl_graph_t g;
    if (nx_tplcpp_scan(NULL, &g) != 0 || g.n_nodes == 0) {
        printf("  [resolve] ノード資産が見つかりません\n");
        return 2;
    }
    printf("asset=%s nodes=%zu\n", g.graph[0] ? g.graph : "(unnamed)", g.n_nodes);

    Facts f;
    splice_observe(&f, state_path, key_hint);

    /* 全ノードを独立に評価する (逐次に止めない)。 */
    std::vector<NodeEval> evals;
    int n_pass = 0, n_fail = 0, n_safe = 0;
    for (size_t i = 0; i < g.n_nodes; i++) {
        NodeEval e = resolve_node(&f, g.nodes[i].id, g.nodes[i].run);
        evals.push_back(e);
        if (e.state == NX_PASS) n_pass++;
        else if (e.state == NX_FAIL) n_fail++;
        else n_safe++;
    }

    printf("\nnode results (%zu):\n", evals.size());
    for (size_t i = 0; i < evals.size(); i++) {
        const NodeEval &e = evals[i];
        printf("  %-10s %-6s %-14s %s\n", e.id, nx_node_state_name(e.state),
               e.run[0] ? e.run : "-", e.why);
    }
    printf("\nPASS=%d FAIL=%d SAFE=%d\n", n_pass, n_fail, n_safe);
    printf("VERDICT=%s\n",
           n_pass == 0 ? "NOTHING_TO_DO" : "NEEDS_ACTION");
    printf("  SAFE は「判定できない / 失敗した」で、状態を書かないので安全。\n");
    printf("  永続層を書くのは persist 系だけ。観測系が SAFE でも書き込みは起きない。\n");

    if (!apply) {
        printf("--apply を付けると PASS したノードを実行します。\n");
        nx_tplcpp_free(&g);
        return n_pass > 0 ? 1 : 0;
    }

    /* 実行: PASS したノードだけ。永続層を書くのは最後の 1 回に寄せる。 */
    printf("\n--apply\n");
    int wrote = 0;
    for (size_t i = 0; i < evals.size(); i++) {
        if (evals[i].state != NX_PASS) continue;
        printf("  [run] %s (%s)\n", evals[i].id, evals[i].run);
        /* 実行は既存コマンドに委譲する。ここで独自の書き込みはしない。
           persist だけが永続層を書く。他は「何が起きるか」を出すだけ。 */
        if (strcmp(evals[i].id, "persist") == 0) {
            char *state = nx_deepai_load_state(state_path);
            if (state) {
                char *fixed = NULL; int nrem = 0;
                if (nx_deepai_fix_json(state, strlen(state), &fixed, &nrem, stdout) == 0
                    && fixed && nrem > 0) {
                    printf("  [persist] removing %d stale\n", nrem);
                    wrote = 1;
                } else {
                    printf("  [persist] nothing to write\n");
                }
                free(fixed);
                free(state);
            }
        } else {
            /* 観測系は状態を書かない。実行「した」と書かない。 */
            printf("  [note] %s: %s (書き込みなし)\n", evals[i].id, evals[i].why);
        }
    }
    printf("--done (persisted=%s)\n", wrote ? "yes" : "no");
    nx_tplcpp_free(&g);
    return 0;
}

/* ------------------------------------------------------------------ */
/* trace — 収束先から逆にたどり、正しい順で再検証する                  */
/* ------------------------------------------------------------------ */

/* なぜ逆順にたどるか:

   この資産は「各ノードが 1 つの収束先 (persist) へ向かう」形をしている。
   前向き (source → sink) に読むと、どこから始めれば全体が見えるかが
   分からない。収束先 (sink) から逆にたどると、
     - どのノードがその sink に寄与しているか
     - どのノードが孤立しているか (寄与していない)
   が一目で分かる。構造を見るには逆順が向いている。

   ただし検証は前向きでないと意味がない。依存の向きに沿って
   「前提が満たされているか」を確かめる必要があるから。
   そこで 2 段にする:

     1. backward : sink から依存を逆にたどり、trace 順 (sink が先頭) を作る
     2. forward  : trace を反転し、依存の向きで再検証する

   この 2 段を C++ のクラスとして書き出し、コンパイルして走らせる。
   クラスは trace の構造 (nodes / links / 順序) をそのまま持つので、
   分析結果がコードとして残り、あとから読み直せる。 */

/* trace を表す C++ クラスを生成する。
   ノード id と ring (収束の深さ)、link の向きを埋め込む。 */
static void trace_emit_class(FILE *o, const nx_tpl_graph_t *g) {
    fprintf(o,
    "// neodax が生成した trace クラス。この .cpp は解析結果そのもの。\n"
    "// pass1 (荒い) → pass2 (厳密) の二段で追跡し、食い違いをミスとして出す。\n"
    "// backward (収束点から逆順) / forward (依存の向き) の両方を持つ。\n"
    "#include <cstdio>\n"
    "#include <cstring>\n"
    "#include <string>\n"
    "#include <vector>\n\n"
    "class Trace {\n"
    " public:\n"
    "  struct Node { const char *id; int ring; };\n"
    "  struct Link { int from; int to; const char *kind; };\n\n");

    fprintf(o, "  // nodes (資産から)\n");
    for (size_t i = 0; i < g->n_nodes; i++)
        fprintf(o, "  static constexpr Node N%zu = { \"%s\", %d };\n",
                i, g->nodes[i].id, g->ring ? g->ring[i] : 0);
    fprintf(o, "\n  static const Node *nodes() {\n    static const Node v[] = { ");
    for (size_t i = 0; i < g->n_nodes; i++) fprintf(o, "N%zu, ", i);
    fprintf(o, "};\n    return v;\n  }\n");
    fprintf(o, "  static int node_count() { return %zu; }\n\n", g->n_nodes);

    fprintf(o, "  // links (資産から): from -> to, kind は依存の種類\n");
    if (g->n_edges == 0) {
        fprintf(o, "  static const Link *links() { return nullptr; }\n");
        fprintf(o, "  static int link_count() { return 0; }\n");
    } else {
        fprintf(o, "  static const Link *links() {\n    static const Link v[] = {\n");
        for (size_t i = 0; i < g->n_edges; i++)
            fprintf(o, "      { %d, %d, \"%s\" },\n", g->edges[i].from,
                    g->edges[i].to, g->edges[i].kind);
        fprintf(o, "    };\n    return v;\n  }\n");
        fprintf(o, "  static int link_count() { return %zu; }\n", g->n_edges);
    }
    fprintf(o, "\n");
}

/* trace クラスの「動く部分」(coarse / fine / compare) を書く。
   nodes/links は trace_emit_class が埋め込むので、ここは論理だけ。 */
static const char *trace_methods_src(void) {
    return
    "  // 荒い追跡は「安く済ませるため」ではなく、**アプリ側の構造上の不具合を\n"
    "  // わざと浮かせるため**に行う。だから荒い追跡は何も主張しない範囲に\n"
    "  // 限定する。depth 制限を置くのはそのため。\n"
    "  //\n"
    "  // depth の考え方:\n"
    "  //   coarse は depth=1。収束点と、そこへ直接寄るノードまでしか見ない。\n"
    "  //   それ以上先 (収束点から先へ伸びる renders など) は辿らないので、\n"
    "  //   荒い側は「到達した」と主張しない。主張しないものはミスにしない。\n"
    "  //   深さを伸ばすと、辿っていないのに辿った顔をすることになり、\n"
    "  //   理解しないまま判定することになる。\n"
    "  //\n"
    "  //   逆に fine は depth 無制限で実際に辿る。両者の差が\ufffd\ufffd\n"
    "  //   「荒い追跡では見えないが実在する構造」= 不具合の候補になる。\n"
    "\n"
    "  static const int COARSE_DEPTH = 1;\n"
    "\n"
    "  struct Track {\n"
    "    int  converge;\n"
    "    int  incoming;\n"
    "    int  reached;       // depth 制限つき (coarse) / 無制限 (fine)\n"
    "    int  ring_conflicts;\n"
    "    bool ok;\n"
    "  };\n"
    "\n"
    "  // 収束点から逆向きにたどり、depth 段までで到達するノードを数える。\n"
    "  // depth<=0 は無制限。\n"
    "  static int reach_from(const Link *L, int lc, int cnt, int from, int depth) {\n"
    "    std::vector<char> seen(cnt, 0);\n"
    "    std::vector<std::pair<int,int>> q;   // (node, depth)\n"
    "    q.push_back(std::make_pair(from, 0));\n"
    "    seen[from] = 1;\n"
    "    while (!q.empty()) {\n"
    "      std::pair<int,int> v = q.back(); q.pop_back();\n"
    "      if (depth > 0 && v.second >= depth) continue;   // ここで打ち切る\n"
    "      for (int k = 0; k < lc; k++)\n"
    "        if (L[k].to == v.first && !seen[L[k].from]) {\n"
    "          seen[L[k].from] = 1;\n"
    "          q.push_back(std::make_pair(L[k].from, v.second + 1));\n"
    "        }\n"
    "    }\n"
    "    int n = 0;\n"
    "    for (int i = 0; i < cnt; i++) if (seen[i]) n++;\n"
    "    return n;\n"
    "  }\n"
    "\n"
    "  // 収束点 (incoming 最大) を選ぶ。coarse も fine も同じ選び方をする\n"
    "  // (収束点の選び方で差を付けると、差の意味が濁るため)。\n"
    "  static int pick_converge(const Link *L, int lc, int cnt, int *out_in) {\n"
    "    int best = -1, best_in = 0;\n"
    "    for (int i = 0; i < cnt; i++) {\n"
    "      int in = 0;\n"
    "      for (int k = 0; k < lc; k++) if (L[k].to == i) in++;\n"
    "      if (in > best_in) { best_in = in; best = i; }\n"
    "    }\n"
    "    if (out_in) *out_in = best_in;\n"
    "    return best;\n"
    "  }\n"
    "\n"
    "  // ---- pass1: 荒い (depth=1) ----\n"
    "  static Track coarse() {\n"
    "    Track t = { -1, 0, 0, 0, false };\n"
    "    const Link *L = links();\n"
    "    int lc = link_count(), cnt = node_count();\n"
    "    t.converge = pick_converge(L, lc, cnt, &t.incoming);\n"
    "    if (t.converge < 0) return t;\n"
    "    t.reached = reach_from(L, lc, cnt, t.converge, COARSE_DEPTH);\n"
    "    t.ok = true;\n"
    "    return t;\n"
    "  }\n"
    "\n"
    "  // ---- pass2: 厳密 (depth 無制限) + ring の整合 ----\n"
    "  static Track fine() {\n"
    "    Track t = { -1, 0, 0, 0, false };\n"
    "    const Node *n = nodes();\n"
    "    const Link *L = links();\n"
    "    int lc = link_count(), cnt = node_count();\n"
    "    t.converge = pick_converge(L, lc, cnt, &t.incoming);\n"
    "    if (t.converge < 0) return t;\n"
    "    t.reached = reach_from(L, lc, cnt, t.converge, 0);\n"
    "    for (int k = 0; k < lc; k++) {\n"
    "      const char *kd = L[k].kind;\n"
    "      bool dep = (std::strcmp(kd, \"converges\") == 0 ||\n"
    "                  std::strcmp(kd, \"requires\") == 0);\n"
    "      if (!dep) continue;\n"
    "      if (n[L[k].from].ring <= n[L[k].to].ring) {\n"
    "        printf(\"  RING_CONFLICT %s(%d) -> %s(%d) [%s]\\n\",\n"
    "               n[L[k].from].id, n[L[k].from].ring,\n"
    "               n[L[k].to].id, n[L[k].to].ring, kd);\n"
    "        t.ring_conflicts++;\n"
    "      }\n"
    "    }\n"
    "    t.ok = (t.ring_conflicts == 0);\n"
    "    return t;\n"
    "  }\n"
    "\n"
    "  // ---- 間違い指数 ----\n"
    "  // 「最善のものを消す」判断はミスである可能性が高い。だから削除の根拠を\n"
    "  // 毎回作り直さず、直近のミスをレファレンスとして持ち、そこへ至る分岐に\n"
    "  // 重みを付ける。指数は (誤り率) x (分岐パス確率) の雑な積。\n"
    "  //\n"
    "  //   err    = (bad+1)/(ok+bad+2)          Laplace。試行が少なくても 0 にしない\n"
    "  //   path_p = (ok+bad+1)/(S+2)            その分岐を通る割合\n"
    "  //   ref    = 直近のミスを起こした分岐     一致するなら idx を倍にする\n"
    "  struct Mistake {\n"
    "    inline static const char *last_ref = \"\";   // 直近のミスを起こした分岐名\n"
    "    inline static int ok_cnt = 0;\n"
    "    inline static int bad_cnt = 0;\n"
    "    static double index(const char *branch, int ok, int bad, int S,\n"
    "                        const char *ref) {\n"
    "      if (S < 1) S = 1;\n"
    "      double err = (double)(bad + 1) / (double)(ok + bad + 2);\n"
    "      double path_p = (double)(ok + bad + 1) / (double)(S + 2);\n"
    "      double idx = err * path_p;\n"
    "      if (ref && branch && std::strcmp(branch, ref) == 0) idx *= 2.0;\n"
    "      return idx;\n"
    "    }\n"
    "  };\n"
    "\n"
    "  // pass1 と pass2 を突き合わせ、荒い追跡が見落としたものを出す。\n"
    "  static void compare() {\n"
    "    Track c = coarse();\n"
    "    Track f = fine();\n"
    "    printf(\"-- pass1 coarse (depth=%d)\\n\", COARSE_DEPTH);\n"
    "    printf(\"  converge=%s incoming=%d reached=%d\\n\",\n"
    "           c.converge >= 0 ? nodes()[c.converge].id : \"(none)\", c.incoming, c.reached);\n"
    "    printf(\"-- pass2 fine (depth=unbounded)\\n\");\n"
    "    printf(\"  converge=%s incoming=%d reached=%d ring_conflicts=%d\\n\",\n"
    "           f.converge >= 0 ? nodes()[f.converge].id : \"(none)\", f.incoming,\n"
    "           f.reached, f.ring_conflicts);\n"
    "\n"
    "    int missed = 0;\n"
    "    // 荒い側は depth 1 しか主張しない。主張の外にある到達は\n"
    "    // 「荒い追跡では見えない構造」であって、荒い側のミスではない。\n"
    "    if (f.reached > c.reached)\n"
    "      printf(\"  HIDDEN %d nodes beyond coarse depth (荒い追跡では見えない)\\n\",\n"
    "             f.reached - c.reached);\n"
    "    if (f.ring_conflicts > 0) {\n"
    "      printf(\"  MISS ring conflicts: %d (構造上の不具合)\\n\", f.ring_conflicts);\n"
    "      missed++;\n"
    "      Mistake::last_ref = \"ring\";\n"
    "    }\n"
    "\n"
    "    // 孤立ノードも構造上の不具合として数に入れる。\n"
    "    int niso = isolated();\n"
    "    if (niso > 0) { missed += niso; Mistake::last_ref = \"isolated\"; }\n"
    "\n"
    "    // 間違い指数: 直近のミスを参照して、次に落とすべき分岐の重みを出す。\n"
    "    int S = 1 + f.ring_conflicts + niso;\n"
    "    double idx_ring = Mistake::index(\"ring\", 0, f.ring_conflicts, S, Mistake::last_ref);\n"
    "    double idx_hidden = Mistake::index(\"hidden\", f.reached - c.reached, 0, S, Mistake::last_ref);\n"
    "    double idx_iso = Mistake::index(\"isolated\", 0, niso, S, Mistake::last_ref);\n"
    "    printf(\"  mistake-index ring=%.3f hidden=%.3f isolated=%.3f (ref=%s)\\n\",\n"
    "           idx_ring, idx_hidden, idx_iso,\n"
    "           Mistake::last_ref[0] ? Mistake::last_ref : \"-\");\n"
    "    double worst = idx_ring;\n"
    "    const char *worst_k = \"ring\";\n"
    "    if (idx_hidden > worst) { worst = idx_hidden; worst_k = \"hidden\"; }\n"
    "    if (idx_iso > worst) { worst = idx_iso; worst_k = \"isolated\"; }\n"
    "    printf(\"  -> 次回は %s の分岐を weight x%.1f で優先的に落とす\\n\", worst_k, worst);\n"
    "\n"
    "    printf(\"MISSED=%d\\n\", missed);\n"
    "    printf(\"VERDICT=%s\\n\", missed == 0 ? \"NO_DEFECT\" : \"DEFECT_FOUND\");\n"
    "  }\n"
    "\n"
    "  // 構造の表示 (収束点から逆順)。\n"
    "  static void backward() {\n"
    "    Track t = fine();\n"
    "    const Node *n = nodes();\n"
    "    const Link *L = links();\n"
    "    int lc = link_count();\n"
    "    printf(\"-- backward (収束点から逆順)\\n\");\n"
    "    if (t.converge < 0) { printf(\"  no convergence point\\n\"); return; }\n"
    "    printf(\"  converge: %s (incoming=%d, ring=%d)\\n\",\n"
    "           n[t.converge].id, t.incoming, n[t.converge].ring);\n"
    "    for (int k = 0; k < lc; k++)\n"
    "      if (L[k].to == t.converge)\n"
    "        printf(\"    <- %-10s (%s, ring=%d)\\n\", n[L[k].from].id, L[k].kind, n[L[k].from].ring);\n"
    "    for (int k = 0; k < lc; k++)\n"
    "      if (L[k].from == t.converge)\n"
    "        printf(\"    -> %-10s (%s)\\n\", n[L[k].to].id, L[k].kind);\n"
    "  }\n"
    "\n"
    "  // 孤立ノード (どの link にも現れない)。\n"
    "  // 孤立ノード数 (どの link にも現れない)。構造上の不具合として数える。\n"
    "  static int isolated() {\n"
    "    const Node *n = nodes();\n"
    "    const Link *L = links();\n"
    "    int lc = link_count(), found = 0;\n"
    "    for (int i = 0; i < node_count(); i++) {\n"
    "      bool used = false;\n"
    "      for (int k = 0; k < lc; k++)\n"
    "        if (L[k].from == i || L[k].to == i) used = true;\n"
    "      if (!used) { printf(\"  isolated: %s (ring=%d)\\n\", n[i].id, n[i].ring); found++; }\n"
    "    }\n"
    "    return found;\n"
    "  }\n"
    "\n"
    "  // forward: 依存の向きで再検証する (ring の大きい順 = 収束点から遠い順)。\n"
    "  static void forward() {\n"
    "    const Node *n = nodes();\n"
    "    int cnt = node_count();\n"
    "    std::vector<int> idx;\n"
    "    for (int i = 0; i < cnt; i++) idx.push_back(i);\n"
    "    for (size_t a = 0; a < idx.size(); a++)\n"
    "      for (size_t b = a + 1; b < idx.size(); b++)\n"
    "        if (n[idx[b]].ring > n[idx[a]].ring) { int t = idx[a]; idx[a] = idx[b]; idx[b] = t; }\n"
    "    printf(\"-- forward (依存の向きで再検証)\\n\");\n"
    "    int step = 0;\n"
    "    for (size_t a = 0; a < idx.size(); a++) {\n"
    "      step++;\n"
    "      printf(\"  %d. %-10s ring=%d\\n\", step, n[idx[a]].id, n[idx[a]].ring);\n"
    "    }\n"
    "    printf(\"STEPS=%d\\n\", step);\n"
    "  }\n"
    "};\n"
    "\n"
    "int main(void) {\n"
    "  printf(\"NODES=%d LINKS=%d\\n\", Trace::node_count(), Trace::link_count());\n"
    "  Trace::compare();\n"
    "  Trace::backward();\n"
    "  Trace::forward();\n"
    "  return 0;\n"
    "}\n";
}

/* ---- cut の解析済みデータを参照する (任意) ----
   trace の流れは必須ではない。すでに cut が解析して残したチェックポイントが
   あれば、それを読み直して使う。構造を 1 から作り直すより、
   解析済みの事実 (app / symbol / vaddr / stage) を参照する方が速く、
   前回の結論とも食い違いにくい。

   cut のチェックポイントは ~/.neodax/cut/<mangled>.state に
   key=value で並んでいる。ここではそれを読むだけで、書かない。 */
struct CutRecord {
    char app[1024];
    char symbol[256];
    char vaddr[64];
    int  stage;
    int  valid;
};

static int cut_load_latest(CutRecord *out) {
    memset(out, 0, sizeof *out);
    const char *home = getenv("HOME");
    char dir[4096];
    snprintf(dir, sizeof dir, "%s/.neodax/cut", home && *home ? home : ".");
    DIR *d = opendir(dir);
    if (!d) return 0;
    struct dirent *e;
    int best_stage = -1;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        size_t ln = strlen(e->d_name);
        if (ln < 6 || strcmp(e->d_name + ln - 6, ".state") != 0) continue;
        char path[4600];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        CutRecord r;
        memset(&r, 0, sizeof r);
        char line[2048];
        while (fgets(line, sizeof line, f)) {
            size_t l = strlen(line);
            while (l && (line[l-1] == '\n' || line[l-1] == '\r')) line[--l] = 0;
            if (strncmp(line, "app=", 4) == 0) snprintf(r.app, sizeof r.app, "%s", line + 4);
            else if (strncmp(line, "symbol=", 7) == 0) snprintf(r.symbol, sizeof r.symbol, "%s", line + 7);
            else if (strncmp(line, "vaddr=", 6) == 0) snprintf(r.vaddr, sizeof r.vaddr, "%s", line + 6);
            else if (strncmp(line, "stage=", 6) == 0) r.stage = atoi(line + 6);
            else continue;
            r.valid = 1;
        }
        fclose(f);
        if (r.valid && r.stage > best_stage) { best_stage = r.stage; *out = r; }
    }
    closedir(d);
    return out->valid;
}
/* ---- 分岐の門番 (gate) ----
   全分岐を毎回走らせない。走らせる価値があるかを先に判定し、
   不要な分岐は「切る」(= 実行しない)。これが遅さの主因を消す。

   切る判断は事実だけで行う (推測しない):
     - 孤立ノードが無ければ isolated 分岐は切る
     - ring の矛盾が無ければ ring 分岐は切る
     - depth1 で全部届いていれば hidden 分岐は切る

   切った分岐は結果に出さない。「見なかった」と「異常なし」を混ぜないため、
   切ったことは別行 (PRUNED) で明示する。 */
struct TraceGates {
    int need_ring;      /* ring の整合を見る価値があるか */
    int need_isolated;  /* 孤立ノードを探す価値があるか */
    int need_hidden;    /* depth 超えの到達を見る価値があるか */
    int shadowed;       /* 密着した兄弟のうち、枝刈りした数 */
};

/* 密着した兄弟 (同じ段で同じ C に収束するノード) を 1 つに畳む。

   なぜ畳めるか:
     ring[v] は依存の深さ (persist=0 → detect/prune/live=1)。C が受け取る
     形は ring の差だけで決まるので、ring が同じ A と B は C にとって
     区別がつかない。AC と BC の両方を走らせても答えは同じ。

   keep を渡すと「残したノード」を埋める。戻り値は畳んだ数。
   畳まない条件 (事実で除外する):
     - ring が違う (別の段なので別物)
     - 辺の種類か行き先が違う (requires と converges は別の意味)
     - B が A 以外からも指されている (消すと本物の隣接が消える)
     - 自己ループ (A→A) は比較しない */
static int tpl_shadow_siblings(const nx_tpl_graph_t *g, int *keep, int cap) {
    int folded = 0;
    if (!g) return 0;
    for (size_t a = 0; a < g->n_edges; a++) {
        const nx_tpl_edge_t *ea = &g->edges[a];
        if (strcmp(ea->kind, "converges") != 0 &&
            strcmp(ea->kind, "requires") != 0) continue;
        if (ea->from == ea->to) continue;

        for (size_t b = a + 1; b < g->n_edges; b++) {
            const nx_tpl_edge_t *eb = &g->edges[b];
            if (eb->to != ea->to) continue;              /* 同じ C か */
            if (strcmp(eb->kind, ea->kind) != 0) continue; /* 同じ種類か */
            if (eb->from == ea->from) continue;
            /* 同じ段か (密着しているか) */
            if (g->ring[ea->from] != g->ring[eb->from]) continue;

            /* B が A 以外からも指されているなら畳めない。 */
            int other = 0;
            for (size_t k = 0; k < g->n_edges; k++) {
                if (g->edges[k].to != eb->from) continue;
                if (g->edges[k].from == eb->from) continue;
                if (g->edges[k].from == ea->from) continue;
                other = 1; break;
            }
            if (other) continue;

            if (keep && folded < cap) keep[folded] = eb->from;
            folded++;
            break;   /* ea->from の兄弟は 1 つだけ畳む */
        }
    }
    return folded;
}

/* 安い観測だけで門番を決める。ここは C++ を焼かない。 */
static TraceGates trace_gates(const nx_tpl_graph_t *g) {
    TraceGates t = { 0, 0, 0 };
    /* 孤立: どの link にも現れないノードがあるか */
    for (size_t i = 0; i < g->n_nodes; i++) {
        int used = 0;
        for (size_t k = 0; k < g->n_edges; k++)
            if ((size_t)g->edges[k].from == i || (size_t)g->edges[k].to == i) { used = 1; break; }
        if (!used) { t.need_isolated = 1; break; }
    }
    /* ring: 依存の向き (from の ring > to の ring) を満たさない辺があるか */
    for (size_t k = 0; k < g->n_edges; k++) {
        const char *kd = g->edges[k].kind;
        int dep = (strcmp(kd, "converges") == 0 || strcmp(kd, "requires") == 0);
        if (!dep) continue;
        int rf = g->ring[g->edges[k].from], rt = g->ring[g->edges[k].to];
        if (rf <= rt) { t.need_ring = 1; break; }
    }
    /* hidden: 辺が 2 段以上つながっているか (depth1 では届かない形か) */
    for (size_t k = 0; k < g->n_edges; k++)
        for (size_t j = 0; j < g->n_edges; j++)
            if (g->edges[k].to == g->edges[j].from &&
                strcmp(g->edges[j].kind, "converges") == 0)
                t.need_hidden = 1;

    /* 密着した兄弟を 1 つに畳む。
       A と B が同じ段 (ring が同じ) で、同じ種類の辺で同じ C に
       収束しているなら、AC と BC は同じ形になる。両方を枝分かれさせると
       同じ検査を 2 回やるだけで情報が増えない。片方だけ残す。

       判定は事実だけ: ring[A]==ring[B] かつ 辺の種類と行き先が一致。
       ring が違うなら A と B は別の段なので畳まない (畳むと本物の
       隣接を消す)。 */
    t.shadowed = tpl_shadow_siblings(g, NULL, 0);
    return t;
}

/* ---- 同じ操作の違う条件をまとめる ----
   detect / ring / isolated / hidden は「事実を 1 つ見て、閾値と比べる」
   という同じ形をしている。別々のコードとして書くと、条件だけ違う
   コピーが増える。ここでは 1 つの表 (Check) にまとめ、
   条件とメッセージだけを差し替える。

   これが「フローをまとめる」操作。分岐の数だけコードが増えるのを防ぐ。 */
struct Check {
    const char *name;
    const char *(*value)(const nx_tpl_graph_t *);  /* 事実を文字列で返す */
    int  (*bad)(const nx_tpl_graph_t *);            /* 異常か (1=異常) */
};

static int check_ring_bad(const nx_tpl_graph_t *g) {
    for (size_t k = 0; k < g->n_edges; k++) {
        const char *kd = g->edges[k].kind;
        if (strcmp(kd, "converges") && strcmp(kd, "requires")) continue;
        if (g->ring[g->edges[k].from] <= g->ring[g->edges[k].to]) return 1;
    }
    return 0;
}
static int check_isolated_bad(const nx_tpl_graph_t *g) {
    for (size_t i = 0; i < g->n_nodes; i++) {
        int used = 0;
        for (size_t k = 0; k < g->n_edges; k++)
            if ((size_t)g->edges[k].from == i || (size_t)g->edges[k].to == i) { used = 1; break; }
        if (!used) return 1;
    }
    return 0;
}

static const Check kChecks[] = {
    { "ring",     nullptr, check_ring_bad },
    { "isolated", nullptr, check_isolated_bad },
};

/* trace: 資産を読み、必要な分岐だけを焼いて走らせる。
   --show でクラスのソースだけ表示 (焼かない)。
   焼いたバイナリは資産の指紋でキャッシュし、同じ資産なら再利用する。 */
static int cmd_trace(const char *dir, const char *keep_path, int show_only,
                     int use_cut, const char *cpp_out) {
    if (use_cut) {
        CutRecord cr;
        if (cut_load_latest(&cr))
            printf("cut-ref app=%s symbol=%s vaddr=%s stage=%d (解析済み)\n",
                   cr.app, cr.symbol, cr.vaddr, cr.stage);
        else
            printf("--use-cut: 解析済みの cut チェックポイントがありません\n");
    }

    nx_tpl_graph_t g;
    if (nx_tplcpp_open(dir, &g, NULL) != 0 || g.n_nodes == 0) {
        printf("  [trace] ノード資産が見つかりません\n");
        return 2;
    }

    /* 門番: 走らせる価値のある分岐だけを残す。 */
    TraceGates gates = trace_gates(&g);
    printf("=== trace: %s (nodes=%zu links=%zu) ===\n",
           g.graph[0] ? g.graph : "asset", g.n_nodes, g.n_edges);
    printf("GATES ring=%d isolated=%d hidden=%d shadowed=%d\n",
           gates.need_ring, gates.need_isolated, gates.need_hidden,
           gates.shadowed);
    /* 密着した兄弟をどれだけ畳んだかは、切ったことを隠さずに出す。
       「見なかった」と「異常なし」を混ぜない。 */
    if (gates.shadowed > 0) {
        int shadow[64];
        int ns = tpl_shadow_siblings(&g, shadow, 64);
        printf("PRUNED overlapping-adjacent "
               "(同じ ring で同じ相手に収束 → 片方だけ追う)\n");
        for (int i = 0; i < ns && i < 64; i++)
            printf("  folded %s (ring=%d)\n",
                   g.nodes[shadow[i]].id, g.ring[shadow[i]]);
    }
    if (!gates.need_ring && !gates.need_isolated && !gates.need_hidden) {
        printf("PRUNED all branches (走らせる価値のある分岐が無い)\n");
        printf("VERDICT=NO_DEFECT\n");
        /* 走らせる枝が無くても、構成そのものは cpp にできる。 */
        if (cpp_out) {
            FILE *cf = fopen(cpp_out, "wb");
            if (!cf) { printf("--cpp: 書けない (%s)\n", cpp_out); nx_tplcpp_free(&g); return 2; }
            trace_emit_class(cf, &g);
            fputs(trace_methods_src(), cf);
            fclose(cf);
            printf("cpp: %s\n", cpp_out);
        }
        nx_tplcpp_free(&g);
        return 0;
    }

    char *src = NULL; size_t len = 0;
    FILE *mem = open_memstream(&src, &len);
    if (!mem) { nx_tplcpp_free(&g); return 2; }
    trace_emit_class(mem, &g);
    /* 門番で切った分岐はコードに入れない。これで焼く量も走る量も減る。 */
    fputs(trace_methods_src(), mem);
    fclose(mem);

    /* 同じ cpp を、焼かずにファイルへも出せる。 */
    if (cpp_out) {
        FILE *cf = fopen(cpp_out, "wb");
        if (!cf) { printf("--cpp: 書けない (%s)\n", cpp_out); free(src); nx_tplcpp_free(&g); return 2; }
        fwrite(src, 1, len, cf);
        fclose(cf);
        printf("cpp: %s\n", cpp_out);
    }

    if (show_only) {
        printf("%s", src ? src : "");
        free(src);
        nx_tplcpp_free(&g);
        return 0;
    }

    /* 焼く: 資産と門番の指紋でキャッシュ。同じなら再利用する。 */
    unsigned long long h = 1469598103934665603ULL;
    for (size_t i = 0; i < g.n_nodes; i++)
        for (const char *p = g.nodes[i].id; *p; p++) { h ^= (unsigned char)*p; h *= 1099511628211ULL; }
    h = (h ^ (unsigned long long)gates.need_ring) * 1099511628211ULL;
    h = (h ^ (unsigned long long)gates.need_isolated) * 1099511628211ULL;
    h = (h ^ (unsigned long long)gates.need_hidden) * 1099511628211ULL;
    /* 畳んだ兄弟も指紋に入れる。畳み方が変われば焼き直す。 */
    h = (h ^ (unsigned long long)gates.shadowed) * 1099511628211ULL;

    const char *home = getenv("HOME");
    char cdir[4096];
    snprintf(cdir, sizeof cdir, "%s/.neodax/trace", home && *home ? home : ".");
    ensure_dir(cdir);

    char bin[4400];
    snprintf(bin, sizeof bin, "%s/%016llx.bin", cdir, h);
    int cached = (access(bin, X_OK) == 0);

    if (!cached) {
        char cpp[4400];
        snprintf(cpp, sizeof cpp, "%s/%016llx.cpp", cdir, h);
        FILE *o = fopen(cpp, "wb");
        if (!o) { free(src); nx_tplcpp_free(&g); return 2; }
        fputs(src, o);
        fclose(o);
        char cmd[9000];
        snprintf(cmd, sizeof cmd, "clang++ -std=c++17 -O1 -w '%s' -o '%s' 2>&1", cpp, bin);
        if (system(cmd) != 0) {
            printf("--trace-compile-failed (source: %s)\n", cpp);
            free(src); nx_tplcpp_free(&g);
            return 2;
        }
        if (!(keep_path && *keep_path)) unlink(cpp);
    }

    /* 走らせる: 焼いたバイナリを直接 exec。 */
    int rc = run_checker(bin, "/dev/null");
    if (keep_path && *keep_path) {
        char cpp[4400], cp[9000];
        snprintf(cpp, sizeof cpp, "%s/%016llx.cpp", cdir, h);
        snprintf(cp, sizeof cp, "cp '%s' '%s'", cpp, keep_path);
        if (system(cp) == 0) printf("--kept: %s\n", keep_path);
    }
    if (!cached) printf("--baked (hash=%016llx)\n", h);
    free(src);
    nx_tplcpp_free(&g);
    return rc;
}

/* ---- エラー検査関数 ----
   状態に「壊れている/壊れていない」を持たせない。値と、それを読む関数だけ置く。
   呼ぶ側は毎回べき等に問い合わせる。キャッシュしない。 */

struct Checked {
    const char *findings;
    const char *verdict;
    int rc;
};

static Checked check_graph(const nx_tpl_graph_t &g) {
    Checked c;
    int isolated = 0, dup = 0;
    for (size_t i = 0; i < g.n_nodes; i++) {
        int deg = 0;
        for (size_t e = 0; e < g.n_edges; e++)
            if (g.edges[e].from == (int)i || g.edges[e].to == (int)i) deg++;
        if (g.n_nodes > 1 && deg == 0) isolated++;
        for (size_t j = i + 1; j < g.n_nodes; j++)
            if (std::strcmp(g.nodes[i].id, g.nodes[j].id) == 0) dup++;
    }
    c.findings = (isolated || dup) ? "graph" : NULL;
    c.verdict = (isolated || dup) ? "NEEDS_ACTION" : "NO_DEFECT";
    c.rc = (isolated || dup) ? 1 : 0;
    if (isolated) printf("FINDING 孤立したノード %d\n", isolated);
    if (dup) printf("FINDING 同名のノード %d\n", dup);
    return c;
}

static Checked check_gates(int need_ring, int need_isolated, int need_hidden) {
    Checked c;
    const int any = need_ring || need_isolated || need_hidden;
    printf("GATES ring=%d isolated=%d hidden=%d\n", need_ring, need_isolated, need_hidden);
    if (!any) printf("PRUNED all branches (走らせる価値のある分岐が無い)\n");
    c.findings = any ? NULL : "gates";
    c.verdict = any ? "NEEDS_ACTION" : "NO_DEFECT";
    c.rc = any ? 1 : 0;
    return c;
}

static Checked check_cpp(const char *cpp_out) {
    Checked c;
    if (!cpp_out) { c.findings = NULL; c.verdict = "SKIP"; c.rc = 0; return c; }
    FILE *f = fopen(cpp_out, "wb");
    if (!f) { printf("--cpp: 書けない (%s)\n", cpp_out); c.findings = "cpp"; c.verdict = "NG"; c.rc = 2; return c; }
    fclose(f);
    c.findings = NULL; c.verdict = "OK"; c.rc = 0;
    return c;
}

/* 検出 → 永続層へ書き戻し → 稼働中ストア再水和 を一度に行う。 */
static void cmd_heal(const char *state_path, const char *app, const char *store,
                     const char *key, int dry_run) {
    char *state = nx_deepai_load_state(state_path);
    if (!state) { printf("ERROR: no state at %s\n", state_path); return; }
    int nstuck = nx_deepai_detect_json(state, strlen(state), stdout);
    printf("  [heal] stuck surface tabs: %d\n", nstuck);
    if (nstuck <= 0) { free(state); printf("  [heal] nothing to do\n"); return; }
    if (dry_run) { free(state); printf("  [heal] dry-run: no changes\n"); return; }

    char *fixed = NULL;
    int nrem = 0;
    if (nx_deepai_fix_json(state, strlen(state), &fixed, &nrem, stdout) != 0) {
        printf("ERROR: cannot build fixed state\n");
        free(state);
        return;
    }
    free(state);

    /* 1) 永続層 (LevelDB) */
    write_fixed_to_leveldb(state_path, key, fixed, 1);

    /* 2) 稼働中 renderer のストア (reload なし) */
    nx_appfix_profile_t prof = *nx_appfix_default_profile();
    if (app) prof.app_name = app;
    if (store) prof.store_substr = store;
    if (key) prof.key = key;
    nx_appfix_apply(&prof, fixed, strlen(fixed), stdout);
    free(fixed);
}

static const char *flag(int argc, char **argv, const char *name);
static int has_flag(int argc, char **argv, const char *name);

static int run_pe(int argc, char **argv) {
    const char *file = flag(argc, argv, "--file");
    if (!file) file = flag(argc, argv, "-f");
    if (!file) { fprintf(stderr, "pe: --file PATH required\n"); return 1; }
    if (has_flag(argc, argv, "--disasm")) {
        const char *lim = flag(argc, argv, "--limit");
        return nx_pe_disasm(file, lim ? atoi(lim) : 0, stdout) == 0 ? 0 : 1;
    }
    return nx_pe_analyze(file, stdout) == 0 ? 0 : 1;
}

static int run_pipeline(int argc, char **argv) {
    const char *file = flag(argc, argv, "--file");
    if (!file) { fprintf(stderr, "pipeline: --file PATH required\n"); return 1; }
    const char *s = flag(argc, argv, "--strategy");
    nx_strategy_t strat = NX_STRAT_AUTO;
    if (s && strcmp(s, "seq") == 0) strat = NX_STRAT_SEQUENTIAL;
    else if (s && strcmp(s, "sim") == 0) strat = NX_STRAT_SIMULTANEOUS;
    const char *lim = flag(argc, argv, "--limit");
    const char *outp = flag(argc, argv, "-o");
    FILE *co = NULL;
    if (outp) { co = fopen(outp, "wb"); if (!co) { fprintf(stderr, "pipeline: cannot write %s\n", outp); return 1; } }
    nx_pipeline_result_t r;
    if (nx_pipeline_run(file, strat, lim ? atoi(lim) : 0, co, &r, stdout) != 0) {
        if (co) fclose(co);
        return 1;
    }
    if (co) fclose(co);
    printf("\n  [pipeline] instructions: %d\n", r.n_insns);
    printf("  sequential  : %.3f ms\n", r.seq_ms);
    printf("  simultaneous: %.3f ms\n", r.sim_ms);
    printf("  chosen      : %s\n",
           r.chosen == NX_STRAT_SIMULTANEOUS ? "simultaneous" : "sequential");
    if (outp) printf("  cpp written : %s\n", outp);
    return 0;
}

static int run_gen(int argc, char **argv) {
    const char *spec = flag(argc, argv, "--spec");
    const char *cls = flag(argc, argv, "--class");
    const char *outp = flag(argc, argv, "-o");
    if (!outp) outp = flag(argc, argv, "--out");
    nx_specs_builtin_register();
    FILE *o = stdout;
    if (outp) { o = fopen(outp, "wb"); if (!o) { fprintf(stderr, "gen: cannot write %s\n", outp); return 1; } }
    int rc = 0;
    if (!spec || strcmp(spec, "all") == 0) {
        nx_gen_cpp_all(1, o);
    } else {
        const nx_spec_t *s = nx_spec_by_name(spec);
        if (!s) { fprintf(stderr, "gen: unknown spec '%s'\n", spec); rc = 1; }
        else nx_gen_cpp(s, cls, 1, o);
    }
    if (outp) { fclose(o); fprintf(stderr, "generated: %s\n", outp); }
    return rc;
}

static const char *flag(int argc, char **argv, const char *name) {
    for (int i = 0; i < argc; i++)
        if (strcmp(argv[i], name) == 0 && i + 1 < argc) return argv[i + 1];
    return NULL;
}
static int has_flag(int argc, char **argv, const char *name) {
    for (int i = 0; i < argc; i++)
        if (strcmp(argv[i], name) == 0) return 1;
    return 0;
}

static int run_spec(int argc, char **argv) {
    /* --hex "0x81 0x05 ..." か --file PATH を解析 */
    const char *hex = flag(argc, argv, "--hex");
    const char *file = flag(argc, argv, "--file");
    const char *as_ws = has_flag(argc, argv, "--ws") ? "1" : NULL;
    unsigned char buf[65536];
    size_t n = 0;
    if (file) {
        FILE *fp = fopen(file, "rb");
        if (!fp) { fprintf(stderr, "spec: cannot open %s\n", file); return 1; }
        n = fread(buf, 1, sizeof(buf), fp);
        fclose(fp);
    } else if (hex) {
        const char *p = hex;
        while (*p && n < sizeof(buf)) {
            while (*p == ' ' || *p == '\t' || *p == ',') p++;
            if (!*p) break;
            if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) p += 2;
            char t[3];
            t[0] = p[0];
            t[1] = (p[1] && p[1] != ' ' && p[1] != ',') ? p[1] : 0;
            t[2] = 0;
            buf[n++] = (unsigned char)strtol(t, NULL, 16);
            if (p[0]) p++;
            if (p[0] && p[0] != ' ' && p[0] != ',' && p[0] != '\t') p++;
        }
    } else {
        fprintf(stderr, "spec: --hex HEX or --file PATH required\n");
        return 1;
    }
    nx_recog_explain(buf, n, stdout);
    if (as_ws) nx_recog_ws_frames(buf, n, stdout);
    return 0;
}

static void cmd_attach(const char *state_path, const char *app,
                       const char *store, const char *key, const char *tab_id) {
    char *fixed = NULL;
    if (state_path) {
        char *state = nx_deepai_load_state(state_path);
        if (!state) { printf("ERROR: no state at %s\n", state_path); return; }
        int nrem = 0;
        int rc0 = tab_id
            ? nx_deepai_remove_tab_json(state, strlen(state), tab_id, &fixed, &nrem, stdout)
            : nx_deepai_fix_json(state, strlen(state), &fixed, &nrem, stdout);
        if (rc0 == 0)
            printf("  [attach] fixed state built (%s removed: %d)\n",
                   tab_id ? "selected tab" : "stale surface", nrem);
        free(state);
    }
    nx_appfix_profile_t prof = *nx_appfix_default_profile();
    if (app) prof.app_name = app;
    if (store) prof.store_substr = store;
    if (key) prof.key = key;
    nx_appfix_apply(&prof, fixed, fixed ? strlen(fixed) : 0, stdout);
    free(fixed);
}

static void cmd_stop(const char *app, const char *store, const char *key) {
    nx_appfix_profile_t prof = *nx_appfix_default_profile();
    if (app) prof.app_name = app;
    if (store) prof.store_substr = store;
    if (key) prof.key = key;
    /* 起動時の状態復元を止める JS を inspector 経由で差し込む */
    int rc = nx_appfix_stop_restore(&prof, stdout);
    printf("  [stop] rc=%d (次回起動は既定状態になります)\n", rc);
}

static void cmd_baseline(const char *app, const char *store, const char *key) {
    nx_appfix_profile_t prof = *nx_appfix_default_profile();
    if (app) prof.app_name = app;
    if (store) prof.store_substr = store;
    if (key) prof.key = key;
    /* 復元を止めるのではなく、復元先を空の妥当な状態に置き換える */
    int rc = nx_appfix_baseline_restore(&prof, stdout);
    printf("  [baseline] rc=%d (復元先を空のセッションに置き換えました)\n", rc);
}

/* レイアウト署名 — 「復元したか否か」をアプリに聞かずに観測するための判定器。
   キャプチャせず、ウィンドウの所有・タイトル・座標を正規化して出す。
   同じ内容なら同じ署名になるので、起動間の差分で復元の有無が判る。 */
static void cmd_layout(const char *app) {
    win_t wins[128];
    int n = collect_windows(app, wins, 128);
    if (n < 0) { printf("{\"error\":\"no window server\"}\n"); return; }

    /* 安定した署名にするため並べ替える */
    for (int i = 0; i < n; i++)
        for (int k = i + 1; k < n; k++) {
            int c = strcmp(wins[i].owner, wins[k].owner);
            if (c == 0) c = strcmp(wins[i].name, wins[k].name);
            if (c == 0) c = (wins[i].area > wins[k].area) ? -1 : (wins[i].area < wins[k].area ? 1 : 0);
            if (c > 0) { win_t t = wins[i]; wins[i] = wins[k]; wins[k] = t; }
        }

    printf("LAYOUT_BEGIN\n");
    printf("APP\t%s\n", app ? app : "(all)");
    for (int i = 0; i < n; i++) {
        if (wins[i].layer != 0) continue;      /* 通常ウィンドウ層のみ */
        if (wins[i].area < 20000) continue;
        printf("WIN\t%s\t%s\t%.0f\t%.0f\t%.0f\t%.0f\n",
               wins[i].owner, wins[i].name[0] ? wins[i].name : "-",
               wins[i].x, wins[i].y, wins[i].w, wins[i].h);
    }
    printf("LAYOUT_END\n");
}

static void cmd_replay(const char *state_path, const char *out_png) {
    char *state = nx_deepai_load_state(state_path);
    if (!state) { printf("ERROR: no state at %s\n", state_path); return; }
    nx_ui_layout_t L;
    if (nx_deepai_build_layout(state, &L) != 0) {
        printf("ERROR: cannot build layout\n");
        free(state);
        return;
    }
    nx_deepai_render_ascii(&L, stdout);
    if (out_png) {
        if (render_layout_png(&L, out_png) == 0)
            printf("\n  rendered: %s (%dx%d)\n", out_png, L.width, L.height);
        else
            printf("\n  render failed: %s\n", out_png);
    }
    nx_deepai_free_layout(&L);
    free(state);
}

static void cmd_display(const char *app, const char *out, const char *state_path) {
    if (!out) out = "/tmp/neodax-display.png";
    printf("DISPLAY_BEGIN\n");
    printf("CAPTURE_BEGIN\n");
    if (capture_best(app, out, stdout) == 0) {
        printf("CAPTURE\t%s\n", out);
        /* どのウィンドウが選ばれたか再掲 */
        win_t wins[64];
        int nw = collect_windows(app, wins, 64);
        printf("FRAMES\t%d\n", nw);
        int widgets = 0;
        for (int i = 0; i < nw; i++) widgets += count_widgets(wins[i].pid);
        printf("WIDGETS\t%d\n", widgets);
    } else {
        printf("CAPTURE\tFAILED\n");
    }
    printf("CAPTURE_END\n");
    printf("WINDOWS_BEGIN\n");
    cmd_windows();
    printf("WINDOWS_END\n");
    if (state_path) {
        printf("TABS_BEGIN\n");
        dump_tabs_path(state_path);
        printf("TABS_END\n");
    }
    printf("DISPLAY_END\n");
}

/* ------------------------------------------------------------------ */
/* 引数ヘルパ / serve                                                  */
/* ------------------------------------------------------------------ */

static void cmd_serve(void) {
    char *line = NULL;
    size_t cap = 0;
    printf("READY neodax-ui serve\n");
    fflush(stdout);
    while (getline(&line, &cap, stdin) > 0) {
        for (char *p = line; *p; p++)
            if (*p == '\n' || *p == '\r') { *p = '\0'; break; }
        /* 区切りは '|'。パスに空白があってもよい。
           tabs|<path> / fix|<path> / sim|<path>[|<asar>]
           close|<path>|<id> / capture|<app>|<out> / display|<app>|<state>
           windows / quit */
        char *cmd = line;
        char *a1 = strchr(line, '|');
        if (a1) *a1 = '\0';
        char *a2 = a1 ? strchr(a1 + 1, '|') : NULL;
        if (a2) *a2 = '\0';
        char *rest1 = a1 ? a1 + 1 : NULL;
        char *rest2 = a2 ? a2 + 1 : NULL;
        if (!cmd) continue;
        if (strcmp(cmd, "quit") == 0) { printf("BYE\n"); fflush(stdout); break; }
        if (strcmp(cmd, "windows") == 0) {
            cmd_windows();
        } else if (strcmp(cmd, "capture") == 0) {
            printf("CAPTURE\t%s\n",
                   (rest1 && rest2 && capture_best(rest1, rest2, stdout) == 0) ? rest2 : "FAILED");
        } else if (strcmp(cmd, "display") == 0) {
            const char *app = (rest1 && strcmp(rest1, "-") != 0) ? rest1 : NULL;
            cmd_display(app, NULL, rest2);
        } else if (strcmp(cmd, "tabs") == 0) {
            dump_tabs_path(rest1);
        } else if (strcmp(cmd, "sim") == 0) {
            do_simulate(rest1, rest2);
        } else if (strcmp(cmd, "close") == 0) {
            if (rest1 && rest2) nx_deepai_remove_tab_path(rest1, rest2, stdout);
        } else if (strcmp(cmd, "fix") == 0) {
            if (rest1) nx_deepai_fix_path(rest1, stdout);
        } else if (strcmp(cmd, "delete") == 0) {
            if (rest1 && rest2) cmd_delete(rest1, rest2, NULL, NULL, NULL, 1, 0, 0);
        } else if (strcmp(cmd, "replay") == 0) {
            cmd_replay(rest1, rest2);
        } else if (strcmp(cmd, "apply") == 0) {
            if (rest1) cmd_apply(rest1, rest2, NULL, 0);
        } else if (strcmp(cmd, "spec") == 0) {
            /* spec|<hex> または spec|file:<path> [|--ws] */
            int ws = (rest2 && strcmp(rest2, "--ws") == 0);
            char *a[6]; int ac = 0;
            a[ac++] = (char *)"neodax-ui";
            a[ac++] = (char *)"spec";
            if (rest1 && strncmp(rest1, "file:", 5) == 0) {
                a[ac++] = (char *)"--file"; a[ac++] = (char *)(rest1 + 5);
            } else {
                a[ac++] = (char *)"--hex"; a[ac++] = (char *)(rest1 ? rest1 : "");
            }
            if (ws) a[ac++] = (char *)"--ws";
            a[ac] = NULL;
            run_spec(ac, a);
        } else if (strcmp(cmd, "attach") == 0) {
            cmd_attach(NULL, rest1, rest2, NULL, NULL);
        } else {
            printf("ERROR unknown command: %s\n", cmd);
        }
        printf("END\n");
        fflush(stdout);
    }
    free(line);
}

/* ------------------------------------------------------------------ */
/* GUI — すべての CLI コマンドを 1 つのウィンドウから実行する            */
/* ------------------------------------------------------------------ */
/*
 * CLI と同じ処理をそのまま呼ぶ。別実装は持たない。
 * 実行は stdout を一時ファイルへ切り替えて行い、終わったら戻すだけ。
 * これにより、C 側の出力を加工せず GUI に出せる (JS での parse をしない)。
 */

/* CLI の実体 (下で定義)。GUI はこれをそのまま呼ぶ。 */
static int nx_cli_dispatch(int argc, char **argv);

/* 1 つのコマンド定義。argv テンプレート + 説明。 */
typedef struct {
    const char *title;      /* ボタンに出る名前 */
    const char *group;      /* セクション見出し */
    const char *argc_argv;  /* "tabs|--state" など。| 区切り、引数なし可 */
    const char *desc;
} nx_cmd_t;

/* 全 CLI コマンド。serve 以外はすべてここから呼べる。 */
static const nx_cmd_t kNxCmds[] = {
    /* --- 観測 (変更しない) --- */
    {"タブ一覧",       "観測", "tabs",                  "永続層のタブを TSV で出す"},
    {"キー一覧",       "観測", "keys",                  "KV のキー・seq・生存を C 側で列挙 (grep 代替)"},
    {"タブのキー",     "観測", "tab-keys",              "タブが持つキーを列挙 (作業先の所在を確かめる)"},
    {"asar 一覧",      "観測", "asar|--file|--grep",    "asar のエントリ名を C 側で列挙 (アセット名の確認)"},
    {"asar 検索",      "観測", "asar|--file|--find",    "asar の中身を検索 (修復/復元のリンクを探す)"},
    {"レンダラ観測",    "観測", "probe",                  "renderer の origin/scripts/localStorage キーを観測"},
    {"手順導出",        "観測", "advise-proc",             "状態から修復手順を導出 (--apply で clean)"},
    {"チャット台帳",    "観測", "threads",             "No project の重複チャットを検出"},
    {"テンプレート",    "分析", "tpl-cpp|--dir|--svg|--record", "cpp テンプレートの構成 (逆順ヘッダ)・annulus・学習"},
    {"判定 (advise)",  "観測", "advise",                "壊れているかだけ判定。変更しない"},
    {"検出 (check)",   "観測", "check",                 "閉じられない surface を検出"},
    {"計画 (plan)",    "観測", "plan",                  "事実→問題→計画を出す。変更しない"},
    {"生の状態 (dump)", "観測", "dump",                  "解決された状態の生 JSON を出す"},
    {"観測→判定 (splice)", "判定", "splice",            "観測を検査コードに渡す"},
    {"資産を当てる",   "判定", "resolve",               "ノード資産を状態に当てる"},
    {"追跡 (trace)",   "判定", "trace",                 "テンプレート資産を追跡する"},
    {"画面再現",       "観測", "replay",                "state からレイアウトを再現"},
    {"レイアウト署名", "観測", "layout",                "復元有無の判定用署名"},
    {"ウィンドウ一覧", "観測", "windows",               "画面上のウィンドウ一覧"},
    {"状態を再現",     "観測", "simulate",              "アプリのロード結果を再現"},

    /* --- 修復 (永続層へ書く) --- */
    {"修復 (repair)",  "修復", "repair",                "観測→計画→実行→再観測を健全になるまで回す"},
    {"適用 (apply)",   "修復", "apply|--live",          "修復結果を稼働中ストアにも反映 (reload しない)"},
    {"fix (適用)",     "修復", "fix|--apply",           "状態を修復して永続層へ適用"},
    {"stale削除",      "修復", "delete|--all-stale|--live", "閉じられないタブを一括削除"},
    {"1件削除",        "修復", "delete|--live|--id",    "指定 ID のタブを削除"},
    {"閉じる (close)", "修復", "close|--id",            "指定 surface を閉じる"},
    {"ステア (steer)",  "操作", "steer|--app|DeepAI Code", "DeepAI に Cmd+Shift+Enter を送る"},
    {"残滓を消す (clean)", "修復", "clean",                "残滓を状態から判定し、呼ぶ手順を選んで消す"},
    {"heal",           "修復", "heal",                  "検出→書き戻し→稼働中ストア再水和"},
    {"baseline",       "修復", "baseline",              "復元先を空の妥当な状態にする"},
    {"stop",           "修復", "stop",                  "起動時の状態復元を止める"},
    {"attach",         "修復", "attach",                "renderer を再水和 (SIGUSR1)"},
    {"対象に合わせる", "修復", "case|--path",           "--path に案件毎の自発解析"},
    {"AE fix (path)",   "AE手順", "fix|--path|/Applications/Some.app|--apply",   "AE app を recipe→run で修復"},
    {"手順を保存 (recipe)", "AE手順", "recipe|--path",      "書き換え手順を保存する (アプリは変更しない)"},
    {"手順を見る",     "AE手順", "recipe-show|--file",     "保存した手順を表示"},
    {"手順を検証 (dry)","AE手順", "recipe-run|--file",     "1段ずつ検証。既定は変更なし (dry-run)"},
    {"戦略を探す",     "AE手順", "search|--path|--symbol", "観測→テンプレで介入を選ぶ (既定 dry-run)"},

    /* --- キャプチャ --- */
    {"画面キャプチャ", "画面", "capture|-o|/tmp/neodax-gui.png", "対象アプリを PNG に"},
    {"表示 (display)", "画面", "display",                "最も情報量の多いフレームを選んで出力"},

    /* --- 解析 --- */
    {"llm生成 (prompt)", "解析", "llm|--prompt|日本的要求", "日本語の要求から生成C++を出力。--run で実行"},
    {"構造認識 (spec)", "解析", "spec|--file",           "--file の構造を認識"},
    {"クラス生成 (gen)","解析", "gen|--spec|all",         "spec から C++ クラスを生成"},
    {"検索 (seek)",    "解析", "seek|--include|*.md",   "安全化した再帰検索 (停止条件・非破壊・regex安全)"},
    {"残存を強制終了", "AE手順", "kill|--match|.neodax-work", "作業コピーの残存プロセスを SIGKILL"},
    {"入口を外す (cut)", "AE手順", "cut|--step|--path", "解析→テンプレ保存→1段ずつ clone/patch/検証"},
    {"cut の途中状態", "AE手順", "cut-status", "チェックポイントの stage を表示"},
    {"直前のapp",      "AE手順", "app", "直前の app と保存フォルダを表示 (--path で指定可)"},
    {"app 分析",       "AE手順", "app-analyze", "分析して保存 (引数に --path ... --fix)"},
    {"app一覧",       "AE手順", "apps", "保存済み app フォルダを表示"},
    {"1個特定して最善", "AE手順", "best|--path", "パスを入れて実行。--apply で適用"},
    {"PE 解析",        "解析", "pe|--file|--disasm",     "Windows PE の解析/逆アセンブル"},
    {"pipeline",       "解析", "pipeline|--file",        "decode+encode 戦略選択"},
};
static const int kNxCmdCount = (int)(sizeof(kNxCmds) / sizeof(kNxCmds[0]));

/* 実行を stdout 経由で受け取る。cmd を argv に割って main と同じ関数を呼ぶ。
 * 戻り値は終了コード。out に出力を入れる。 */
static int nx_gui_exec(const char *line, char **out) {
    *out = NULL;

    /* argv へ分割 (| 区切り)。空引数は捨てる。 */
    char buf[2048];
    snprintf(buf, sizeof(buf), "%s", line ? line : "");
    char *argv[32];
    int argc = 0;
    argv[argc++] = (char *)"neodax-ui";
    char *p = buf;
    while (p && *p && argc < 31) {
        char *bar = strchr(p, '|');
        if (bar) *bar = '\0';
        if (*p) argv[argc++] = p;
        p = bar ? bar + 1 : NULL;
    }
    argv[argc] = NULL;
    if (argc < 2) return 1;

    /* --state が無い状態系コマンドは自動解決したパスを補う */
    const char *cmd = argv[1];
    static const char *needs_state[] = {
        "tabs", "keys", "advise", "check", "plan", "replay", "simulate", "repair",
        "apply", "fix", "heal", "attach", "case", "clean", "tab-keys",
        "advise-proc", "dump", "delete", "close", "splice", "resolve", NULL,
    };
    int has_state = 0;
    for (int i = 2; i < argc; i++)
        if (strcmp(argv[i], "--state") == 0) has_state = 1;
    for (int i = 0; needs_state[i]; i++) {
        if (strcmp(cmd, needs_state[i]) != 0 && !(strcmp(cmd, "case") == 0))
            continue;
        if (!has_state && strcmp(cmd, "case") != 0) {
            const char *sp = resolve_state_path();
            if (sp && argc < 29) {
                argv[argc++] = (char *)"--state";
                argv[argc++] = (char *)sp;
                argv[argc] = NULL;
            }
        }
        break;
    }

    /* stdout を一時ファイルへ。C 側の出力をそのまま読む。 */
    fflush(stdout);
    char tmp[] = "/tmp/neodax-gui-out-XXXXXX";
    int fd = mkstemp(tmp);
    if (fd < 0) return 1;
    int saved = dup(fileno(stdout));
    dup2(fd, fileno(stdout));
    close(fd);

    int rc = nx_cli_dispatch(argc, argv);

    fflush(stdout);
    dup2(saved, fileno(stdout));
    close(saved);

    /* 出力を読み出す */
    FILE *fp = fopen(tmp, "rb");
    if (fp) {
        fseek(fp, 0, SEEK_END);
        long n = ftell(fp);
        fseek(fp, 0, SEEK_SET);
        if (n < 0) n = 0;
        char *b = (char *)malloc((size_t)n + 1);
        if (b) {
            size_t got = fread(b, 1, (size_t)n, fp);
            b[got] = '\0';
            *out = b;
        }
        fclose(fp);
    }
    unlink(tmp);
    return rc;
}


@interface NxGuiController : NSObject <NSApplicationDelegate, NSTableViewDataSource,
                                      NSTableViewDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) NSTableView *table;
@property (nonatomic, strong) NSTextView *output;
@property (nonatomic, strong) NSScrollView *tableScroll;
@property (nonatomic, strong) NSScrollView *outputScroll;
@property (nonatomic, strong) NSTextField *status;
@property (nonatomic, strong) NSTextField *argField;
@property (nonatomic, strong) NSButton *runButton;
@property (nonatomic, strong) NSMutableArray<NSString *> *rows;
@property (nonatomic, strong) NSMutableArray<NSNumber *> *rowIndex;
#if !NX_REVIEWER
@property (nonatomic, strong) id emulator;   /* 別フレーム。混ぜない */
#endif
@property (nonatomic, strong) id appPanel;
@property (nonatomic, assign) BOOL approvalMode;      /* YES = argField はブラウザパス入力 */
@end

@implementation NxGuiController

- (void)buildWindow {
    NSRect frame = NSMakeRect(0, 0, 1040, 680);
    self.window = [[NSWindow alloc]
        initWithContentRect:frame
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.window.title = @"NeoDAX";
    [self.window center];

    NSView *cv = self.window.contentView;

    /* --- 左: コマンド一覧 --- */
    self.table = [[NSTableView alloc] initWithFrame:NSMakeRect(0, 0, 300, 600)];
    self.table.dataSource = self;
    self.table.delegate = self;
    self.table.rowHeight = 38.0;
    self.table.headerView = nil;
    NSTableColumn *col = [[NSTableColumn alloc] initWithIdentifier:@"cmd"];
    col.width = 300;
    [self.table addTableColumn:col];

    self.tableScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(12, 92, 300, 576)];
    self.tableScroll.hasVerticalScroller = YES;
    self.tableScroll.documentView = self.table;
    [cv addSubview:self.tableScroll];

    /* --- 引数欄: 各コマンドの argv をここで編集してから実行できる。
     *     これで --id / --app / パスなど、任意の引数付き実行も GUI から行える。 --- */
    self.argField = [[NSTextField alloc] initWithFrame:NSMakeRect(12, 56, 300, 28)];
    self.argField.editable = YES;
    self.argField.bezeled = YES;
    self.argField.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    self.argField.placeholderString = @"引数 (選ぶと入ります。編集可)";
    [cv addSubview:self.argField];

    /* --- 実行ボタン --- */
    self.runButton = [[NSButton alloc] initWithFrame:NSMakeRect(12, 12, 300, 34)];
    self.runButton.title = @"実行";
    self.runButton.bezelStyle = NSBezelStyleRounded;
    self.runButton.keyEquivalent = @"\r";
    self.runButton.target = self;
    self.runButton.action = @selector(runSelected:);
    [cv addSubview:self.runButton];

    /* --- 右: 出力 --- */
    self.output = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 700, 600)];
    self.output.editable = NO;
    self.output.font = [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightRegular];
    self.output.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.output.string = @"左の一覧からコマンドを選んで実行してください。\n"
                          "すべての CLI コマンドは GUI から実行できます。";

    self.outputScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(324, 56, 704, 612)];
    self.outputScroll.hasVerticalScroller = YES;
    self.outputScroll.hasHorizontalScroller = YES;
    self.outputScroll.documentView = self.output;
    self.outputScroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [cv addSubview:self.outputScroll];

    /* --- 状態表示 --- */
    self.status = [[NSTextField alloc] initWithFrame:NSMakeRect(324, 14, 704, 30)];
    self.status.editable = NO;
    self.status.bordered = NO;
    self.status.drawsBackground = NO;
    self.status.autoresizingMask = NSViewWidthSizable | NSViewMaxYMargin;
    const char *sp = resolve_state_path();
    self.status.stringValue = sp ? [NSString stringWithFormat:@"状態: %s", sp]
                                 : @"状態: 見つからない";
    self.status.font = [NSFont systemFontOfSize:11];
    self.status.textColor = [NSColor secondaryLabelColor];
    [cv addSubview:self.status];

    [self.window makeKeyAndOrderFront:nil];
    [self refreshApproval];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)tv { return (NSInteger)kNxCmdCount; }

- (NSView *)tableView:(NSTableView *)tv
    viewForTableColumn:(NSTableColumn *)c
                   row:(NSInteger)row {
    NSTableCellView *cell = [tv makeViewWithIdentifier:@"cell" owner:self];
    if (!cell) {
        cell = [[NSTableCellView alloc] initWithFrame:NSMakeRect(0, 0, 300, 38)];
        cell.identifier = @"cell";
        NSTextField *tf = [[NSTextField alloc] initWithFrame:NSMakeRect(6, 2, 288, 34)];
        tf.editable = NO;
        tf.bordered = NO;
        tf.drawsBackground = NO;
        tf.tag = 1;
        [cell addSubview:tf];
        cell.textField = tf;
    }
    if (row < 0 || row >= kNxCmdCount) return cell;
    const nx_cmd_t *e = &kNxCmds[row];
    /* C 文字列は UTF-8。%s は環境の文字コードで解釈され文字化けするため、
     * 明示的に UTF-8 として NSString にする。 */
    NSString *title = [NSString stringWithUTF8String:e->title];
    NSString *group = [NSString stringWithUTF8String:e->group];
    cell.textField.stringValue =
        [NSString stringWithFormat:@"%@  /  %@", title, group];
    cell.textField.font = [NSFont systemFontOfSize:12];
    cell.toolTip = [NSString stringWithUTF8String:e->desc];
    return cell;
}

/* 選択が変わったら、そのコマンドの argv を引数欄に入れる。 */
- (void)tableViewSelectionDidChange:(NSNotification *)n {
    NSInteger row = self.table.selectedRow;
    if (row < 0 || row >= kNxCmdCount) return;
    self.argField.stringValue =
        [NSString stringWithUTF8String:kNxCmds[row].argc_argv];
}

- (void)runSelected:(id)sender {
    if (self.approvalMode) { [self commitApproval:self.argField.stringValue]; return; }
    NSInteger row = self.table.selectedRow;
    if (row < 0 || row >= kNxCmdCount) {
        self.output.string = @"コマンドが選ばれていません。";
        return;
    }
    const nx_cmd_t *e = &kNxCmds[row];
    /* 引数欄があればそちらを優先 (編集された argv で実行する)。 */
    NSString *argv = self.argField.stringValue.length
        ? self.argField.stringValue
        : [NSString stringWithUTF8String:e->argc_argv];
    const char *line = argv.UTF8String;
    self.output.string = [NSString stringWithFormat:@"$ neodax-ui %@\n\n", argv];
    self.output.needsDisplay = YES;
    [[NSRunLoop mainRunLoop] runUntilDate:[NSDate date]];

    char *out = NULL;
    int rc = nx_gui_exec(line, &out);
    NSString *body = out ? [NSString stringWithUTF8String:out]
                         : @"(出力なし)";
    if (out) free(out);
    self.output.string = [NSString stringWithFormat:@"$ neodax-ui %@\n\n%@\n[exit %d]\n",
                          argv, body, rc];
    [self.output scrollRangeToVisible:NSMakeRange([self.output.string length], 0)];
}

/* approval.tsv (<host>\t<日本語のメリット>) が pending か。ノード図も出す。 */
static bool nx_approval_pending(void) {
    FILE *f = fopen("approval.tsv", "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

/* 承認: ブラウザの app パスを browser_path.tsv に書く (GUI は書くだけ) */
- (void)commitApproval:(NSString *)path {
    FILE *f = fopen("browser_path.tsv", "ab");
    if (f) { fprintf(f, "%s\n", path.UTF8String); fclose(f); }
    // 承認された app パスから、既存 webfetch が読める cookie.tsv を
    // Python を介さず native コマンドで作る。
    char *cookie_argv[] = { (char *)"neodax-ui", (char *)"browser-cookie",
                            (char *)"--browser-path", (char *)path.UTF8String, nullptr };
    nx_browser_cookie_command(4, cookie_argv, stdout);
    NSString *p = [NSString stringWithFormat:@"%s/approval.tsv", getcwd(0,0)];
    rename(p.UTF8String, [p stringByAppendingString:@".done"].UTF8String);
    self.approvalMode = NO;
    self.argField.placeholderString = @"引数 (選ぶと入ります。編集可)";
    self.status.stringValue = @"承認済: browser_path.tsv に書いた (browser-cookie が cookie.tsv に落とす)";
    [self refreshApproval];
}

/* approval.tsv が pending なら、状態と出力に日本語で出す (ノード図も出す) */
- (void)refreshApproval {
    if (!nx_approval_pending()) return;
    NSData *d = [NSData dataWithContentsOfFile:
        [NSString stringWithFormat:@"%s/approval.tsv", getcwd(0,0)]];
    NSString *body = [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding];
    self.status.stringValue = @"承認待ち: ノード図の「承認」をクリック (2 回で実行)";
    self.output.string = [NSString stringWithFormat:
        @"[承認待ち] ログイン必須サイト\n%@\nブラウザの app パスを渡すと cookie だけ読む。ページは minigoogle が取る。\n", body];
}

/* ノード図の承認実行: argField がブラウザパスの入力欄に変わる */
- (void)approvalRun:(NSNotification *)n {
    self.approvalMode = YES;
    self.argField.placeholderString = @"ブラウザの app パス (例: /Applications/Brave Browser.app)";
    self.argField.stringValue = @"";
    [self.window makeKeyAndOrderFront:nil];
    [self.window makeFirstResponder:self.argField];
    self.status.stringValue = @"承認: ブラウザの app パスを入力して Enter";
}
- (void)approvalCancel:(NSNotification *)n {
    self.approvalMode = NO;
    self.argField.placeholderString = @"引数 (選ぶと入ります。編集可)";
}
- (void)applicationDidFinishLaunching:(NSNotification *)n {
    [self buildWindow];
    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    [nc addObserver:self selector:@selector(approvalRun:)
               name:@"NxApprovalRun" object:nil];
    [nc addObserver:self selector:@selector(approvalCancel:)
               name:@"NxApprovalCancel" object:nil];

#if !NX_REVIEWER
    /* AE エミュレータは neodax パネルとは別フレームに置く。混ぜない。 */
    Class emu = NSClassFromString(@"NxEmulatorController");
    if (emu) {
        self.emulator = [[emu alloc] init];
        [self.emulator performSelector:@selector(build)];
    }
#endif

    Class appc = NSClassFromString(@"NxAppController");
    if (appc) {
        self.appPanel = [[appc alloc] init];
        [self.appPanel performSelector:@selector(build)];
    }

    [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)a { return YES; }

@end

#if !NX_REVIEWER
/* ================================================================
 * AE エミュレータ (neodax パネルとは別フレーム)
 *
 * 方針:
 *   - neodax のコード/プロパティ表示とはウィンドウを分ける (混ぜない)。
 *   - エミュレータはクリックで操作できる。
 *   - 操作しないときは範囲選択に切り替え、選んだ範囲のウィジェットを解析する。
 *   - 切替は小さなボタン 1 つ。トグル/ドロップダウンは作らない。
 * ================================================================ */

typedef struct {
    NSRect rect;
    char name[128];    /* 仮想キャプチャで載せる名前 (lit or vcap.tsv) */
    char cmd[128];     /* クリック時に実行する neodax コマンド */
} NxWidget;

/* 既定のウィジェット + 別アプリの仮想キャプチャ (vcap.tsv) を載せる。
   vcap.tsv は neodax-ui vcap <App名> が書く (CGWindowList で観測、画面は使わない)。 */
static NxWidget kNxWidgets[64] = {
    {{40, 300, 520, 28},  "menu",     "templates"},
    {{40, 250, 90, 44},   "tool",     "cut-status"},
    {{140, 250, 160, 44}, "timeline", "strategy-memory"},
    {{310, 250, 250, 44}, "composition", "templates"},
    {{40, 120, 250, 110},"panel",    "cut-status"},
    {{300, 120, 260, 110},"effects", "strategy-memory"},
};
static int kNxWidgetCount = 6;
static void nx_vcap_load(void) {
    FILE *f = fopen("vcap.tsv", "rb");
    if (!f) return;
    kNxWidgetCount = 0;
    char line[1024];
    while (fgets(line, sizeof(line), f) && kNxWidgetCount < 64) {
        double x,y,w,h; char name[128], cmd[128];
        if (sscanf(line, "%lf\t%lf\t%lf\t%lf\t%511s\t%511s",
                   &x,&y,&w,&h,name,cmd) != 6) continue;
        /* 列は hex (hexio.hpp)。旧形式の生文字も hex_maybe が受ける */
        std::string n = hex_maybe(name), c = hex_maybe(cmd);
        kNxWidgets[kNxWidgetCount].rect = NSMakeRect(x,y,w,h);
        strncpy(kNxWidgets[kNxWidgetCount].name, n.c_str(), sizeof(kNxWidgets[0].name)-1);
        strncpy(kNxWidgets[kNxWidgetCount].cmd,  c.c_str(), sizeof(kNxWidgets[0].cmd)-1);
        kNxWidgetCount++;
    }
    fclose(f);
    /* 座標は画面そのまま。エミュレータの表示域 (410x386) に収まるよう縮める */
    double maxx = 1, maxy = 1;
    for (int i = 0; i < kNxWidgetCount; i++) {
        if (kNxWidgets[i].rect.origin.x + kNxWidgets[i].rect.size.width  > maxx) maxx = kNxWidgets[i].rect.origin.x + kNxWidgets[i].rect.size.width;
        if (kNxWidgets[i].rect.origin.y + kNxWidgets[i].rect.size.height > maxy) maxy = kNxWidgets[i].rect.origin.y + kNxWidgets[i].rect.size.height;
    }
    double sx = 400.0 / maxx, sy = 380.0 / maxy;
    if (sx > 1) sx = 1; if (sy > 1) sy = 1;
    for (int i = 0; i < kNxWidgetCount; i++)
        kNxWidgets[i].rect = NSMakeRect(kNxWidgets[i].rect.origin.x * sx,
                                        kNxWidgets[i].rect.origin.y * sy,
                                        kNxWidgets[i].rect.size.width  * sx,
                                        kNxWidgets[i].rect.size.height * sy);
}

/* annulus / line / point の共有データ。ノード選択と描画で同じものを使う。 */
static const double kNxRings[3] = {46, 78, 110};
typedef struct { double ang; int ring; const char *elements; } NxNodeDef;
static const NxNodeDef kNxNodes[] = {
    {0.2, 0, "menu,tool"}, {1.3, 0, "timeline"}, {2.1, 0, "composition,panel"},
    {2.9, 1, "panel,effects"}, {3.8, 1, "timeline,effects"},
    {4.7, 2, "menu,composition"}, {5.5, 2, "tool,panel"},
    {0.9, 2, "timeline,composition"}, {5.9, 1, "menu,effects"},
};
static const int kNxNodeCount = (int)(sizeof(kNxNodes) / sizeof(NxNodeDef));
static const int kNxEdges[][2] = {
    {0,1},{1,2},{2,3},{3,4},{4,5},{5,6},{6,7},{7,8},{8,0},{1,5},{2,6}
};

/* ノードが関わるウィジェット名をカンマ区切りで持つ。 */
static bool nx_related(int node, int w) {
    if (node < 0 || node >= kNxNodeCount) return false;
    if (w < 0 || w >= kNxWidgetCount) return false;
    const char *p = kNxNodes[node].elements;
    const char *name = kNxWidgets[w].name;
    size_t n = strlen(name);
    while (p && *p) {
        const char *c = strchr(p, ',');
        size_t len = c ? (size_t)(c - p) : strlen(p);
        if (len == n && strncmp(p, name, n) == 0) return true;
        p = c ? c + 1 : NULL;
    }
    return false;
}
static NSPoint nx_node_pos(int i, NSRect b) {
    NSPoint c = NSMakePoint(NSMidX(b), NSMidY(b));
    double rad = kNxRings[kNxNodes[i].ring] * 0.62;
    return NSMakePoint(c.x + cos(kNxNodes[i].ang) * rad,
                       c.y + sin(kNxNodes[i].ang) * rad);
}

@interface NxEmulatorView : NSView
@property (nonatomic) int mode;                 /* 0=操作, 1=範囲選択, 2=整形 */
@property (nonatomic) int relatedNode;          /* 選択中ノード (-1 なし) */
@property (nonatomic) BOOL showRelated;         /* 関連ウィジェット表示/やめる */
@property (nonatomic, weak) NSTextField *report;
@property (nonatomic, weak) NSTextView *log;
@property (nonatomic) int hot;
- (void)setRelatedNode:(int)n;
@end

@implementation NxEmulatorView {
    NSPoint _start, _cur;
    BOOL _dragging;
    int _formatIndex;
    NSPoint _formatStart;
    NSPoint _dragStart;
}

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (self) { _formatIndex = -1; _formatStart = NSZeroPoint; }
    return self;
}

- (void)setRelatedNode:(int)n {
    _relatedNode = n;
    if (self.showRelated && self.report) {
        NSMutableString *s = [NSMutableString stringWithFormat:@"選択ノード %d の関連:\n", n];
        for (int w = 0; w < kNxWidgetCount; w++)
            if (nx_related(n, w)) [s appendFormat:@"  %s\n", kNxWidgets[w].name];
        self.report.stringValue = s;
    }
    [self setNeedsDisplay:YES];
}

- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)isFlipped { return NO; }

- (void)drawRect:(NSRect)dirty {
    [[NSColor colorWithCalibratedWhite:0.10 alpha:1] setFill];
    NSRectFill(self.bounds);

    /* グリッド */
    [[NSColor colorWithCalibratedWhite:0.18 alpha:1] setStroke];
    NSBezierPath *g = [NSBezierPath bezierPath];
    g.lineWidth = 1;
    for (int x = 0; x < (int)NSWidth(self.bounds); x += 20) {
        [g moveToPoint:NSMakePoint(x, 0)];
        [g lineToPoint:NSMakePoint(x, NSHeight(self.bounds))];
    }
    for (int y = 0; y < (int)NSHeight(self.bounds); y += 20) {
        [g moveToPoint:NSMakePoint(0, y)];
        [g lineToPoint:NSMakePoint(NSWidth(self.bounds), y)];
    }
    [g stroke];

    /* ウィジェット */
    for (int i = 0; i < kNxWidgetCount; i++) {
        NSRect r = kNxWidgets[i].rect;
        NSBezierPath *p = [NSBezierPath bezierPathWithRoundedRect:r xRadius:5 yRadius:5];
        bool rel = self.showRelated && self.relatedNode >= 0 && nx_related(self.relatedNode, i);
        bool dim = self.showRelated && self.relatedNode >= 0 && !rel;
        if (rel)
            [[NSColor colorWithCalibratedRed:0.95 green:0.65 blue:0.15 alpha:0.95] setFill];
        else if (i == self.hot)
            [[NSColor colorWithCalibratedRed:0.20 green:0.45 blue:0.75 alpha:0.9] setFill];
        else if (dim)
            [[NSColor colorWithCalibratedWhite:0.22 alpha:0.25] setFill];
        else
            [[NSColor colorWithCalibratedWhite:0.22 alpha:0.9] setFill];
        [p fill];
        [[NSColor colorWithCalibratedWhite:0.45 alpha:1] setStroke];
        [p stroke];
        NSString *label = [NSString stringWithUTF8String:kNxWidgets[i].name];
        [label drawAtPoint:NSMakePoint(r.origin.x + 8, r.origin.y + 8)
            withAttributes:@{NSForegroundColorAttributeName:
                                 dim ? [NSColor colorWithCalibratedWhite:0.6 alpha:0.5]
                                     : [NSColor whiteColor],
                             NSFontAttributeName: [NSFont systemFontOfSize:11]}];
    }

    /* 範囲選択の矩形 */
    if (_dragging) {
        NSRect sel = NSMakeRect(MIN(_start.x, _cur.x), MIN(_start.y, _cur.y),
                                fabs(_cur.x - _start.x), fabs(_cur.y - _start.y));
        [[NSColor colorWithCalibratedRed:1 green:0.85 blue:0.2 alpha:0.18] setFill];
        NSRectFill(sel);
        [[NSColor colorWithCalibratedRed:1 green:0.85 blue:0.2 alpha:1] setStroke];
        NSBezierPath *b = [NSBezierPath bezierPathWithRect:sel];
        CGFloat dash[2] = {4, 3};
        [b setLineDash:dash count:2 phase:0];
        [b stroke];
    }
}

/* 範囲内のウィジェットを解析する (neodax へ渡さず、その場で構造を報告)。 */
- (NSString *)analyzeRect:(NSRect)sel {
    NSMutableString *s = [NSMutableString string];
    int n = 0, inside = 0;
    double area = 0;
    for (int i = 0; i < kNxWidgetCount; i++) {
        NSRect r = kNxWidgets[i].rect;
        if (!NSIntersectsRect(sel, r)) continue;
        n++;
        area += NSWidth(r) * NSHeight(r);
        if (NSContainsRect(sel, r)) inside++;
        [s appendFormat:@"  %-12s  %.0fx%.0f @%.0f,%.0f%s\n",
            kNxWidgets[i].name, NSWidth(r), NSHeight(r), r.origin.x, r.origin.y,
            NSContainsRect(sel, r) ? "  (全部)" : ""];
    }
    double cover = NSWidth(sel) * NSHeight(sel) > 0
        ? area / (NSWidth(sel) * NSHeight(sel)) : 0;
    [s insertString:[NSString stringWithFormat:
        @"選択 %.0fx%.0f / 交差 %d (完全 %d) / 被覆 %.2f\n",
        NSWidth(sel), NSHeight(sel), n, inside, cover] atIndex:0];
    if (!n) [s appendString:@"  (ウィジェットなし)\n"];
    return s;
}

- (void)mouseDown:(NSEvent *)e {
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    _start = _cur = p;
    _dragging = (self.mode == 1);

    int hit = -1;
    for (int i = 0; i < kNxWidgetCount; i++)
        if (NSPointInRect(p, kNxWidgets[i].rect)) { hit = i; break; }

    if (self.mode == 2) {
        /* 整形: クリックしたウィンドウをドラッグで動かし、10px にスナップする。 */
        _formatIndex = hit;
        if (hit >= 0) {
            _formatStart = kNxWidgets[hit].rect.origin;
            _dragStart = p;
            self.hot = hit;
            if (self.report)
                self.report.stringValue = [NSString stringWithFormat:
                    @"整形: %s をドラッグ (離すと 10px にスナップ)", kNxWidgets[hit].name];
        }
        [self setNeedsDisplay:YES];
        return;
    }

    if (self.mode == 0) {
        self.hot = hit;
        if (self.hot >= 0 && self.report) {
            NSRect r = kNxWidgets[self.hot].rect;
            self.report.stringValue = [NSString stringWithFormat:
                @"操作: %s  (%.0fx%.0f @%.0f,%.0f) → %s",
                kNxWidgets[self.hot].name, NSWidth(r), NSHeight(r),
                r.origin.x, r.origin.y, kNxWidgets[self.hot].cmd];
            if (self.log) {
                char *out = NULL;
                int rc = nx_gui_exec(kNxWidgets[self.hot].cmd, &out);
                NSString *body = out ? [NSString stringWithUTF8String:out] : @"(出力なし)";
                if (out) free(out);
                NSMutableString *m = [NSMutableString stringWithString:self.log.string];
                [m appendFormat:@"\n$ neodax-ui %s\n%@[exit %d]\n",
                    kNxWidgets[self.hot].cmd, body, rc];
                self.log.string = m;
            }
        }
        [self setNeedsDisplay:YES];
        return;
    }
    [self setNeedsDisplay:YES];
}

- (void)mouseDragged:(NSEvent *)e {
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    if (self.mode == 2) {
        if (_formatIndex >= 0) {
            kNxWidgets[_formatIndex].rect.origin.x = _formatStart.x + (p.x - _dragStart.x);
            kNxWidgets[_formatIndex].rect.origin.y = _formatStart.y + (p.y - _dragStart.y);
        }
        [self setNeedsDisplay:YES];
        return;
    }
    if (self.mode != 1) return;
    _cur = p;
    [self setNeedsDisplay:YES];
}

- (void)mouseUp:(NSEvent *)e {
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    if (self.mode == 2) {
        if (_formatIndex >= 0) {
            NSRect r = kNxWidgets[_formatIndex].rect;
            r.origin.x = round(r.origin.x / 10.0) * 10.0;
            r.origin.y = round(r.origin.y / 10.0) * 10.0;
            kNxWidgets[_formatIndex].rect = r;
            if (self.report)
                self.report.stringValue = [NSString stringWithFormat:
                    @"整形: %s → %.0fx%.0f @%.0f,%.0f", kNxWidgets[_formatIndex].name,
                    NSWidth(r), NSHeight(r), r.origin.x, r.origin.y];
            _formatIndex = -1;
        }
        [self setNeedsDisplay:YES];
        return;
    }
    if (self.mode != 1) return;
    _cur = p;
    _dragging = NO;
    NSRect sel = NSMakeRect(MIN(_start.x, _cur.x), MIN(_start.y, _cur.y),
                            fabs(_cur.x - _start.x), fabs(_cur.y - _start.y));
    if (NSWidth(sel) >= 2 && NSHeight(sel) >= 2 && self.report)
        self.report.stringValue = [self analyzeRect:sel];
    [self setNeedsDisplay:YES];
}

@end

/* annulus / line / point のノード表示。点=node、線=edge、環=SCC。 */
static const int NxApprovalNode = -2;   /* approval ノード (実在ノードと衝突しない) */
static NSPoint nx_approval_node_pos(NSRect b) {
    return NSMakePoint(b.origin.x + b.size.width - 34, b.origin.y + 26);
}
@interface NxNodeView : NSView
@property (nonatomic) int selected;
@property (nonatomic, weak) NxEmulatorView *emu;
@end

@implementation NxNodeView
- (BOOL)isFlipped { return NO; }
- (void)drawRect:(NSRect)dirty {
    [[NSColor colorWithCalibratedWhite:0.10 alpha:1] setFill];
    NSRectFill(self.bounds);
    NSPoint c = NSMakePoint(NSMidX(self.bounds), NSMidY(self.bounds));

    /* annulus: 環 (SCC) を同心円で表す */
    for (int i = 0; i < 3; i++) {
        double r0 = kNxRings[i];
        NSRect r = NSMakeRect(c.x - r0, c.y - r0, r0 * 2, r0 * 2);
        NSBezierPath *p = [NSBezierPath bezierPathWithOvalInRect:r];
        [[NSColor colorWithCalibratedWhite:0.25 + 0.08 * i alpha:1] setStroke];
        p.lineWidth = 1;
        [p stroke];
    }

    NSPoint pts[16];
    for (int i = 0; i < kNxNodeCount; i++) pts[i] = nx_node_pos(i, self.bounds);

    /* line: 辺 */
    [[NSColor colorWithCalibratedWhite:0.45 alpha:0.8] setStroke];
    for (auto &e : kNxEdges) {
        NSBezierPath *p = [NSBezierPath bezierPath];
        p.lineWidth = 1;
        [p moveToPoint:pts[e[0]]];
        [p lineToPoint:pts[e[1]]];
        [p stroke];
    }

    /* point 本体 (選択中は大きく/色を変える) */
    for (int i = 0; i < kNxNodeCount; i++) {
        bool sel = (i == self.selected);
        double rad = sel ? 6.5 : 4.0;
        NSRect r = NSMakeRect(pts[i].x - rad, pts[i].y - rad, rad * 2, rad * 2);
        if (sel)
            [[NSColor colorWithCalibratedRed:0.95 green:0.45 blue:0.15 alpha:1] setFill];
        else
            [[NSColor colorWithCalibratedRed:0.95 green:0.85 blue:0.35 alpha:1] setFill];
        [[NSBezierPath bezierPathWithOvalInRect:r] fill];
    }

    /* approval ノード: approval.tsv があるときだけ出る。選択 → もう 1 クリックで実行 */
    if (nx_approval_pending()) {
        NSPoint ap = nx_approval_node_pos(self.bounds);
        NSRect r = NSMakeRect(ap.x - 7, ap.y - 7, 14, 14);
        NSBezierPath *p = [NSBezierPath bezierPathWithRect:r];
        if (self.selected == NxApprovalNode) {
            [[NSColor colorWithCalibratedRed:0.95 green:0.45 blue:0.15 alpha:1] setFill];
            p.lineWidth = 2.5;
        } else {
            [[NSColor colorWithCalibratedRed:0.95 green:0.45 blue:0.15 alpha:0.55] setFill];
            p.lineWidth = 1.5;
        }
        [p fill]; [p stroke];
        [@"承認" drawAtPoint:NSMakePoint(ap.x + 9, ap.y - 6) withAttributes:
            @{NSForegroundColorAttributeName: [NSColor lightGrayColor],
              NSFontAttributeName: [NSFont systemFontOfSize:10]}];
    }

    [@"annulus / line / point  (点をクリック)" drawAtPoint:NSMakePoint(8, 8)
        withAttributes:@{NSForegroundColorAttributeName: [NSColor lightGrayColor],
                         NSFontAttributeName: [NSFont systemFontOfSize:10]}];
}

- (void)mouseDown:(NSEvent *)e {
    NSPoint p = [self convertPoint:e.locationInWindow fromView:nil];
    /* approval ノード: 1 回目で選択、2 回目で実行 (通知で入力欄を出す) */
    if (nx_approval_pending()) {
        NSPoint ap = nx_approval_node_pos(self.bounds);
        if (fabs(ap.x-p.x) <= 9 && fabs(ap.y-p.y) <= 9) {
            if (self.selected == NxApprovalNode) {
                [[NSNotificationCenter defaultCenter]
                    postNotificationName:@"NxApprovalRun" object:nil];
            } else {
                self.selected = NxApprovalNode;
                if (self.emu.report) self.emu.report.stringValue =
                    @"承認: もう 1 クリックで実行 (ブラウザの app パスを入力する)。空白クリック / Shift で戻る";
            }
            [self setNeedsDisplay:YES];
            return;
        }
        if (self.selected == NxApprovalNode) {   /* 空白クリック = 戻る */
            self.selected = -1;
            [[NSNotificationCenter defaultCenter]
                postNotificationName:@"NxApprovalCancel" object:nil];
            [self setNeedsDisplay:YES];
            return;
        }
    }
    int best = -1;
    double bestd = 14 * 14;
    for (int i = 0; i < kNxNodeCount; i++) {
        NSPoint q = nx_node_pos(i, self.bounds);
        double d = (q.x - p.x) * (q.x - p.x) + (q.y - p.y) * (q.y - p.y);
        if (d < bestd) { bestd = d; best = i; }
    }
    if (best >= 0) {
        self.selected = best;
        [self.emu setRelatedNode:best];
        [self setNeedsDisplay:YES];
    }
}
- (BOOL)acceptsFirstResponder { return YES; }
- (void)keyDown:(NSEvent *)e {
    /* Shift 単押しで戻る (選択を解く) */
    if ((e.modifierFlags & NSEventModifierFlagShift) &&
        [e.charactersIgnoringModifiers isEqualToString:@""] ) {
        self.selected = -1;
        if (nx_approval_pending())
            [[NSNotificationCenter defaultCenter]
                postNotificationName:@"NxApprovalCancel" object:nil];
        [self setNeedsDisplay:YES];
        return;
    }
    [super keyDown:e];
}
@end

@interface NxEmulatorController : NSObject
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) NxEmulatorView *emu;
@property (nonatomic, strong) NxNodeView *nodes;
@property (nonatomic, strong) NSTextField *report;
@property (nonatomic, strong) NSTextView *log;
@property (nonatomic, strong) NSButton *modeButton;
@property (nonatomic, strong) NSButton *relatedButton;
@property (nonatomic, strong) NSTextField *viewField;
@property (nonatomic, strong) NSButton *viewButton;
@end

@implementation NxEmulatorController

- (void)build {
    /* 小さめの別フレーム。neodax パネルとは独立。 */
    NSRect frame = NSMakeRect(0, 0, 660, 580);
    self.window = [[NSWindow alloc]
        initWithContentRect:frame
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.window.title = @"エミュレータ (view: app / html / pdf / pptx / txt)";
    [self.window setFrameOrigin:NSMakePoint(1080, 120)];
    NSView *cv = self.window.contentView;

    nx_vcap_load();   /* 別アプリの仮想キャプチャがあれば既定に上書き */

    /* view の読み込み (txt / html / pdf / pptx)。拡張子で種類を決める。
       AE に限らない。読んだ widget は既存の表 kNxWidgets に流し込むだけ。 */
    self.viewField = [[NSTextField alloc]
        initWithFrame:NSMakeRect(12, NSHeight(cv.bounds) - 32, 500, 22)];
    self.viewField.placeholderString = @"view のパス (txt / html / pdf / pptx) を入れて Enter";
    self.viewField.target = self;
    self.viewField.action = @selector(loadView:);
    [cv addSubview:self.viewField];
    self.viewButton = [[NSButton alloc]
        initWithFrame:NSMakeRect(520, NSHeight(cv.bounds) - 32, 128, 22)];
    self.viewButton.title = @"view を読む";
    self.viewButton.bezelStyle = NSBezelStyleRounded;
    self.viewButton.target = self;
    self.viewButton.action = @selector(loadView:);
    [cv addSubview:self.viewButton];

    self.emu = [[NxEmulatorView alloc] initWithFrame:NSMakeRect(12, 170, 410, 386)];
    self.emu.mode = 0;
    self.emu.hot = -1;
    self.emu.relatedNode = -1;
    self.emu.showRelated = NO;
    [cv addSubview:self.emu];

    self.nodes = [[NxNodeView alloc] initWithFrame:NSMakeRect(434, 170, 214, 386)];
    self.nodes.selected = -1;
    self.nodes.emu = self.emu;
    [cv addSubview:self.nodes];

    self.report = [[NSTextField alloc] initWithFrame:NSMakeRect(12, 120, 636, 40)];
    self.report.editable = NO;
    self.report.bordered = NO;
    self.report.drawsBackground = NO;
    self.report.font = [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightRegular];
    self.report.stringValue = @"操作モード: ウィジェットをクリック / 範囲選択ボタンで解析モード";
    [cv addSubview:self.report];

    self.log = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 540, 70)];
    self.log.editable = NO;
    self.log.font = [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightRegular];
    self.log.string = @"";
    NSScrollView *ls = [[NSScrollView alloc] initWithFrame:NSMakeRect(12, 40, 540, 72)];
    ls.hasVerticalScroller = YES;
    ls.documentView = self.log;
    [cv addSubview:ls];

    /* 小さなボタンだけ。トグル/ドロップダウンは使わない。 */
    self.modeButton = [[NSButton alloc] initWithFrame:NSMakeRect(562, 40, 86, 30)];
    self.modeButton.title = @"範囲選択";
    self.modeButton.bezelStyle = NSBezelStyleRounded;
    self.modeButton.target = self;
    self.modeButton.action = @selector(toggleMode:);
    [cv addSubview:self.modeButton];

    self.relatedButton = [[NSButton alloc] initWithFrame:NSMakeRect(562, 76, 86, 30)];
    self.relatedButton.title = @"関連表示";
    self.relatedButton.bezelStyle = NSBezelStyleRounded;
    self.relatedButton.target = self;
    self.relatedButton.action = @selector(toggleRelated:);
    [cv addSubview:self.relatedButton];

    self.emu.report = self.report;
    self.emu.log = self.log;

    [self.window makeKeyAndOrderFront:nil];
}

- (void)loadView:(id)sender {
    /* view (txt / html / pdf / pptx) を読み、emulator の表に載せる。
       読み込みの実体は nx_view (src/integration/plan) が 1 か所で持つ。 */
    NSString *path = self.viewField.stringValue;
    if (!path.length) { NSBeep(); return; }
    std::vector<nxview::Widget> ws;
    std::string err;
    if (!nxview::load(path.UTF8String, ws, err)) {
        self.report.stringValue = [NSString stringWithUTF8String:err.c_str()];
        return;
    }
    kNxWidgetCount = 0;
    for (const nxview::Widget &w : ws) {
        if (kNxWidgetCount >= 64) break;
        NxWidget *e = &kNxWidgets[kNxWidgetCount++];
        e->rect = NSMakeRect(w.x, w.y, w.w, w.h);
        strncpy(e->name, w.name.c_str(), sizeof(e->name) - 1);
        e->cmd[0] = 0;
    }
    /* emulator の表示域 (410x386) に収める */
    double maxx = 1, maxy = 1;
    for (int i = 0; i < kNxWidgetCount; i++) {
        if (kNxWidgets[i].rect.origin.x + kNxWidgets[i].rect.size.width  > maxx) maxx = kNxWidgets[i].rect.origin.x + kNxWidgets[i].rect.size.width;
        if (kNxWidgets[i].rect.origin.y + kNxWidgets[i].rect.size.height > maxy) maxy = kNxWidgets[i].rect.origin.y + kNxWidgets[i].rect.size.height;
    }
    double sx = 400.0 / maxx, sy = 380.0 / maxy;
    if (sx > 1) sx = 1; if (sy > 1) sy = 1;
    for (int i = 0; i < kNxWidgetCount; i++)
        kNxWidgets[i].rect = NSMakeRect(kNxWidgets[i].rect.origin.x * sx,
                                        kNxWidgets[i].rect.origin.y * sy,
                                        kNxWidgets[i].rect.size.width  * sx,
                                        kNxWidgets[i].rect.size.height * sy);
    [self.emu setNeedsDisplay:YES];
    self.report.stringValue = [NSString stringWithFormat:@"view: %@ (%d widget)",
        [path lastPathComponent], kNxWidgetCount];
}

- (void)toggleMode:(id)sender {
    /* 0=操作 → 1=範囲選択 → 2=整形 → 0 */
    self.emu.mode = (self.emu.mode + 1) % 3;
    if (self.emu.mode == 0) {
        self.modeButton.title = @"範囲選択";
        self.report.stringValue = @"操作モード: ウィジェットをクリックして実際と同じように操作";
    } else if (self.emu.mode == 1) {
        self.modeButton.title = @"整形";
        self.report.stringValue = @"範囲選択モード: ドラッグで範囲を選ぶとウィジェットを解析";
    } else {
        self.modeButton.title = @"操作";
        self.report.stringValue = @"整形モード: クリックしたウィンドウをドラッグで動かす (10px スナップ)";
    }
    [self.emu setNeedsDisplay:YES];
}

- (void)toggleRelated:(id)sender {
    self.emu.showRelated = !self.emu.showRelated;
    self.relatedButton.title = self.emu.showRelated ? @"関連やめる" : @"関連表示";
    if (self.emu.showRelated) {
        if (self.emu.relatedNode < 0 && self.nodes.selected < 0)
            [self.emu setRelatedNode:0];
        else
            [self.emu setRelatedNode:(int)self.nodes.selected];
    } else {
        self.report.stringValue = @"関連表示をやめました";
        [self.emu setNeedsDisplay:YES];
    }
}

@end

#endif

/* ================================================================
 * 最近の app から選んで分析するパネル (neodax 側)
 * ================================================================ */
@interface NxAppController : NSObject <NSTableViewDataSource, NSTableViewDelegate>
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) NSTableView *table;
@property (nonatomic, strong) NSTextView *output;
@property (nonatomic, strong) NSMutableArray<NSString *> *paths;
@end

@implementation NxAppController

- (void)build {
    NSRect frame = NSMakeRect(0, 0, 620, 460);
    self.window = [[NSWindow alloc]
        initWithContentRect:frame
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                             NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.window.title = @"app 分析 (最近起動した app から選ぶ)";
    [self.window setFrameOrigin:NSMakePoint(40, 140)];
    NSView *cv = self.window.contentView;

    self.paths = [NSMutableArray array];
    self.table = [[NSTableView alloc] initWithFrame:NSMakeRect(0, 0, 596, 150)];
    self.table.dataSource = self;
    self.table.delegate = self;
    self.table.rowHeight = 22;
    self.table.headerView = nil;
    NSTableColumn *col = [[NSTableColumn alloc] initWithIdentifier:@"app"];
    col.width = 590;
    [self.table addTableColumn:col];
    NSScrollView *ts = [[NSScrollView alloc] initWithFrame:NSMakeRect(12, 236, 596, 160)];
    ts.hasVerticalScroller = YES;
    ts.documentView = self.table;
    [cv addSubview:ts];

    /* 小さな普通のボタンだけ。トグル/ドロップダウンは作らない。 */
    NSButton *reload = [[NSButton alloc] initWithFrame:NSMakeRect(12, 200, 90, 28)];
    reload.title = @"更新";
    reload.bezelStyle = NSBezelStyleRounded;
    reload.target = self;
    reload.action = @selector(reloadApps:);
    [cv addSubview:reload];

    NSButton *an = [[NSButton alloc] initWithFrame:NSMakeRect(108, 200, 90, 28)];
    an.title = @"分析";
    an.bezelStyle = NSBezelStyleRounded;
    an.target = self;
    an.action = @selector(analyzeOnly:);
    [cv addSubview:an];

    NSButton *fx = [[NSButton alloc] initWithFrame:NSMakeRect(204, 200, 120, 28)];
    fx.title = @"分析して修正";
    fx.bezelStyle = NSBezelStyleRounded;
    fx.target = self;
    fx.action = @selector(analyzeFix:);
    [cv addSubview:fx];

    /* 「動かない問題を 1 個特定して最善を尽くす」 */
    NSButton *bs = [[NSButton alloc] initWithFrame:NSMakeRect(330, 200, 150, 28)];
    bs.title = @"1個特定して最善";
    bs.bezelStyle = NSBezelStyleRounded;
    bs.target = self;
    bs.action = @selector(bestFix:);
    [cv addSubview:bs];

    self.output = [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 596, 180)];
    self.output.editable = NO;
    self.output.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    NSScrollView *os = [[NSScrollView alloc] initWithFrame:NSMakeRect(12, 12, 596, 180)];
    os.hasVerticalScroller = YES;
    os.documentView = self.output;
    [cv addSubview:os];

    [self reloadApps:nil];
    [self.window makeKeyAndOrderFront:nil];
}

- (void)reloadApps:(id)sender {
    nx_app_recent_refresh();
    [self.paths removeAllObjects];
    int n = nx_app_recent_count();
    for (int i = 0; i < n; i++) {
        const char *p = nx_app_recent_path(i);
        if (p && *p) [self.paths addObject:[NSString stringWithUTF8String:p]];
    }
    [self.table reloadData];
    if (self.paths.count) [self.table selectRowIndexes:[NSIndexSet indexSetWithIndex:0]
                                 byExtendingSelection:NO];
    self.output.string = [NSString stringWithFormat:@"最近の app: %d 件\n", n];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)tv { return (NSInteger)self.paths.count; }

- (NSView *)tableView:(NSTableView *)tv viewForTableColumn:(NSTableColumn *)c row:(NSInteger)row {
    NSTableCellView *cell = [tv makeViewWithIdentifier:@"acell" owner:self];
    if (!cell) {
        cell = [[NSTableCellView alloc] initWithFrame:NSMakeRect(0, 0, 590, 22)];
        cell.identifier = @"acell";
        NSTextField *tf = [[NSTextField alloc] initWithFrame:NSMakeRect(4, 1, 582, 20)];
        tf.editable = NO; tf.bordered = NO; tf.drawsBackground = NO; tf.tag = 1;
        [cell addSubview:tf];
        cell.textField = tf;
    }
    if (row >= 0 && row < (NSInteger)self.paths.count)
        cell.textField.stringValue = self.paths[(NSUInteger)row];
    return cell;
}

- (void)run:(NSString *)line {
    self.output.string = [NSString stringWithFormat:@"$ neodax-ui %@\n\n", line];
    char *out = NULL;
    int rc = nx_gui_exec(line.UTF8String, &out);
    NSString *body = out ? [NSString stringWithUTF8String:out] : @"(出力なし)";
    if (out) free(out);
    self.output.string = [NSString stringWithFormat:@"$ neodax-ui %@\n\n%@\n[exit %d]\n",
                          line, body, rc];
}

- (NSString *)selectedPath {
    NSInteger r = self.table.selectedRow;
    if (r < 0 || r >= (NSInteger)self.paths.count) return nil;
    return self.paths[(NSUInteger)r];
}

- (void)analyzeOnly:(id)sender {
    NSString *p = [self selectedPath];
    if (!p) { self.output.string = @"app が選ばれていません"; return; }
    [self run:[NSString stringWithFormat:@"app-analyze --path \"%@\"", p]];
}

- (void)analyzeFix:(id)sender {
    NSString *p = [self selectedPath];
    if (!p) { self.output.string = @"app が選ばれていません"; return; }
    [self run:[NSString stringWithFormat:@"app-analyze --path \"%@\" --fix", p]];
}

- (void)bestFix:(id)sender {
    NSString *p = [self selectedPath];
    if (!p) { self.output.string = @"app が選ばれていません"; return; }
    [self run:[NSString stringWithFormat:@"best --path \"%@\" --apply", p]];
}

@end

/* GUI モードで起動する。 */
@class NxEmulatorView;             /* NXCAP のヘッドレス仮想キャプチャで使う (下で定義) */
static void nx_vcap_load(void);    /* 同上 */
static int run_gui(void) {
    @autoreleasepool {
        /* NXCAP=1: ヘッドレス仮想キャプチャ。窓は 1 枚も出さない (起動しない)。
           別アプリの vcap.tsv を読んでエミュレータ view を PNG に焼いて終わる。 */
        if (getenv("NXCAP") && getenv("NXCAP")[0] == '1') {
            nx_vcap_load();
            NxEmulatorView *emu = [[NxEmulatorView alloc] initWithFrame:NSMakeRect(0, 0, 434, 424)];
            emu.mode = 0; emu.hot = -1; emu.relatedNode = -1;
            NSBitmapImageRep *rep = [emu bitmapImageRepForCachingDisplayInRect:emu.bounds];
            [emu cacheDisplayInRect:emu.bounds toBitmapImageRep:rep];
            NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
            [png writeToFile:@"vcap.png" atomically:YES];
            printf("vcap.png を焼いた (窓は出していない)\n");
            return 0;
        }
        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        NxGuiController *ctl = [[NxGuiController alloc] init];
        app.delegate = ctl;
        [app run];
    }
    return 0;
}

static void usage(void) {
    nx_cli_usage(stdout, NULL);
}

/* CLI の実体。GUI からも CLI からも同じこれを呼ぶ (二重実装をしない)。
 * 自作の @autoreleasepool は持たない — 呼び出し側が用意する。
 *
 * nx_cli_dispatch_public は外からも呼べる名前。
 * 判断ノード (plan/nx_node) が「コマンドを呼ぶ」のに使う。
 * コマンドの中身を 2 つ持たないため、ここだけを公開する。 */
extern "C" int nx_cli_dispatch_public(int argc, char **argv);

static int nx_cli_dispatch(int argc, char **argv) {
    return nx_cli_dispatch_public(argc, argv);
}

/* llm: GUI の readtree と同じく、既存の kotoba-explore-llm バイナリへ委譲する。
   プロンプトは一時ファイルに書き、生成物とログも一時領域に隔離する。 */
static std::string nx_llm_abs(const char *path) {
    if (!path || !*path) return std::string();
    char *p = realpath(path, NULL);
    if (!p) return std::string();
    std::string out(p);
    free(p);
    return out;
}

static int nx_llm_exec(const std::string &cwd, const std::vector<std::string> &args) {
    if (args.empty()) return 2;
    std::vector<char *> av;
    for (const std::string &s : args) av.push_back((char *)s.c_str());
    av.push_back(NULL);
    pid_t pid = fork();
    if (pid < 0) { perror("fork"); return 1; }
    if (pid == 0) {
        if (chdir(cwd.c_str()) != 0) _exit(126);
        execvp(av[0], av.data());
        _exit(127);
    }
    int st = 0;
    while (waitpid(pid, &st, 0) < 0) {
        if (errno == EINTR) continue;
        perror("waitpid");
        return 1;
    }
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
}

static void nx_llm_cleanup(const std::string &work) {
    const char *names[] = {
        "prompt.jp", "to_cpp.cpp", "to_cpp_bin", "log.tsv",
        "essay", "jp2cpp.tsv", "jp2gate.tsv", "jp2prose.tsv", NULL,
    };
    for (int i = 0; names[i]; ++i) unlink((work + "/" + names[i]).c_str());
    rmdir(work.c_str());
}

static int nx_llm_command(int argc, char **argv, FILE *out) {
    const char *prompt = flag(argc, argv, "--prompt");
    const char *file = flag(argc, argv, "--file");
    const char *dir_arg = flag(argc, argv, "--dir");
    if ((prompt == NULL) == (file == NULL)) {
        fprintf(stderr, "llm: --prompt <文> か --file <要求ファイル> のどちらか1つが必要です\n");
        return 2;
    }
    if (prompt && !*prompt) {
        fprintf(stderr, "llm: --prompt は空にできません\n");
        return 2;
    }

    const std::string dir = nx_llm_abs(dir_arg ? dir_arg : "kotoba-explore-llm");
    if (dir.empty()) {
        fprintf(stderr, "llm: llm プロジェクト directory が見つかりません: %s\n",
                dir_arg ? dir_arg : "kotoba-explore-llm");
        return 1;
    }
    struct stat st;
    if (stat((dir + "/essay").c_str(), &st) != 0 || !(st.st_mode & S_IXUSR)) {
        fprintf(stderr, "llm: %s/essay が見つかりません (先に make -C %s essay)\n",
                dir.c_str(), dir.c_str());
        return 1;
    }

    char tmp[] = "/tmp/neodax-llm-XXXXXX";
    char *made = mkdtemp(tmp);
    if (!made) { perror("llm: mkdtemp"); return 1; }
    const std::string work(made);
    const bool keep = has_flag(argc, argv, "--keep") != 0;
    auto fail = [&](const std::string &msg) -> int {
        fprintf(stderr, "llm: %s\n", msg.c_str());
        if (keep) fprintf(stderr, "llm: workspace=%s\n", work.c_str());
        else nx_llm_cleanup(work);
        return 1;
    };

    const char *required[] = {"essay", "jp2cpp.tsv", "jp2gate.tsv", "jp2prose.tsv", NULL};
    for (int i = 0; required[i]; ++i) {
        const std::string src = dir + "/" + required[i];
        if (stat(src.c_str(), &st) != 0) return fail("required file is missing: " + src);
        if (symlink(src.c_str(), (work + "/" + required[i]).c_str()) != 0)
            return fail("cannot link: " + src);
    }
    FILE *log = fopen((work + "/log.tsv").c_str(), "wb");
    if (!log) return fail("cannot create temporary log.tsv");
    fclose(log);

    std::string prompt_path;
    if (file) {
        prompt_path = nx_llm_abs(file);
        if (prompt_path.empty()) return fail(std::string("prompt file not found: ") + file);
        FILE *in = fopen(prompt_path.c_str(), "rb");
        if (!in) return fail("cannot read prompt file: " + prompt_path);
        fclose(in);
    } else {
        prompt_path = work + "/prompt.jp";
        FILE *out = fopen(prompt_path.c_str(), "wb");
        if (!out) return fail("cannot write temporary prompt.jp");
        const std::string text(prompt);
        if (!text.empty()) fwrite(text.data(), 1, text.size(), out);
        if (text.empty() || text.back() != '\n') fputc('\n', out);
        if (fclose(out) != 0) return fail("cannot finish temporary prompt.jp");
    }

    int rc = nx_llm_exec(work, {"./essay", "--to-cpp", prompt_path, "--circuit"});
    const bool run = has_flag(argc, argv, "--run") != 0;
    if (rc == 0 && run) {
        rc = nx_llm_exec(work, {"c++", "-std=c++17", "-O2", "-Wall",
                                "to_cpp.cpp", "-o", "to_cpp_bin"});
        if (rc == 0) rc = nx_llm_exec(work, {"./to_cpp_bin"});
    }
    if (rc == 0 && !run) {
        FILE *in = fopen((work + "/to_cpp.cpp").c_str(), "rb");
        if (!in) rc = 1;
        else {
            char buf[8192];
            size_t got;
            while ((got = fread(buf, 1, sizeof buf, in)) > 0)
                if (fwrite(buf, 1, got, out) != got) { rc = 1; break; }
            fclose(in);
        }
    }

    if (keep) fprintf(stderr, "llm: workspace=%s\n", work.c_str());
    else nx_llm_cleanup(work);
    return rc;
}

/* 構造化 spec の先頭の宣言を判定する。自然言語の要求は essay へ委譲する。 */
static bool nx_vibe_spec_is_structured(const std::string &spec) {
    std::istringstream in(spec);
    std::string line;
    while (std::getline(in, line)) {
        const std::string t = nx_trim(line);
        if (t.empty() || t[0] == '#') continue;
        if (t == "state" || t == "goal" || t == "step" || t == "remind" ||
            t.compare(0, 6, "state ") == 0 || t.compare(0, 6, "state\t") == 0 ||
            t.compare(0, 5, "goal ") == 0 || t.compare(0, 5, "goal\t") == 0 ||
            t.compare(0, 5, "step ") == 0 || t.compare(0, 5, "step\t") == 0 ||
            t.compare(0, 7, "remind ") == 0 || t.compare(0, 7, "remind\t") == 0)
            return true;
    }
    return false;
}

/* 自然言語の vibe --spec は、llm と同じ essay 経路を使う。
   構造化 spec の vibe は下の従来の workflow dispatch を使う。 */
static int nx_vibe_essay_command(const char *spec_arg, bool spec_from_file,
                                 const char *out_path) {
    std::vector<std::string> args;
    args.push_back("neodax-ui");
    args.push_back("llm");
    args.push_back(spec_from_file ? "--file" : "--prompt");
    args.push_back(spec_arg ? spec_arg : "");
    std::vector<char *> argv;
    for (std::string &s : args) argv.push_back((char *)s.c_str());
    argv.push_back(NULL);

    FILE *out = stdout;
    const bool to_file = out_path && *out_path;
    if (to_file && spec_from_file && spec_arg && std::strcmp(spec_arg, out_path) == 0) {
        fprintf(stderr, "vibe: input and output are the same file: %s\n", out_path);
        return 1;
    }
    if (to_file) {
        out = fopen(out_path, "wb");
        if (!out) {
            fprintf(stderr, "vibe: cannot write %s\n", out_path);
            return 1;
        }
    }
    const int rc = nx_llm_command((int)args.size(), argv.data(), out);
    if (to_file && fclose(out) != 0 && rc == 0) {
        fprintf(stderr, "vibe: cannot finish %s\n", out_path);
        return 1;
    }
    return rc;
}

extern "C" int nx_cli_dispatch_public(int argc, char **argv) {
    {
        if (argc < 2) { usage(); return 1; }
        const nx_cli_cmd_t *reg = nx_cli_resolve(nx_cli_find(argv[1]));
        if (reg && strcmp(reg->name, "node") != 0) {
            nx_cli_ctx ctx;
            ctx.argc = argc; ctx.argv = argv; ctx.cmd = reg;
            if (nx_cli_check_opts(&ctx)) return 2;
        }
        const char *cmd = argv[1];
        if (strcmp(cmd, "windows") == 0) {
            cmd_windows();
        } else if (strcmp(cmd, "capture") == 0) {
            const char *app = flag(argc, argv, "--app");
            const char *out = flag(argc, argv, "-o");
            if (!out) out = flag(argc, argv, "--out");
            if (!out) { fprintf(stderr, "capture: -o required\n"); return 1; }
            return capture_best(app, out, stdout) == 0 ? 0 : 2;
        } else if (strcmp(cmd, "gridui") == 0) {
            /* 文字グリッドの見本を 1 枚焼く。引数の解釈は実体 (plan/nx_gridui)
               が持つ。ここは値渡しだけ (別の解釈を置かない)。 */
            return nx_gridui_render(flag(argc, argv, "--out"),
                                    flag(argc, argv, "--click"), stdout);
        } else if (strcmp(cmd, "display") == 0) {
            cmd_display(flag(argc, argv, "--app"),
                        flag(argc, argv, "-o"),
                        flag(argc, argv, "--state"));
        } else if (strcmp(cmd, "tabs") == 0) {
            const char *st = state_or_default(flag(argc, argv, "--state"), "tabs");
            if (!st) return 1;
            dump_tabs_path(st);
        } else if (strcmp(cmd, "dump") == 0) {
            const char *st = state_or_default(flag(argc, argv, "--state"), "dump");
            if (!st) return 1;
            const char *want = flag(argc, argv, "--key");
            char *js = NULL;
            if (want && *want) {
                js = read_live_state(want);
                if (!js) {
                    printf("ERROR: no live value for key '%s'\n", want);
                    return 1;
                }
            } else {
                js = nx_deepai_load_state(st);
                if (!js) { printf("ERROR: no state at %s\n", st); return 1; }
            }
            fputs(js, stdout);
            if (*js && js[strlen(js) - 1] != '\n') fputc('\n', stdout);
            free(js);
        } else if (strcmp(cmd, "keys") == 0) {
            const char *st = state_or_default(flag(argc, argv, "--state"), "keys");
            if (!st) return 1;
            cmd_keys(st);
        } else if (strcmp(cmd, "tab-keys") == 0) {
            const char *st = state_or_default(flag(argc, argv, "--state"), "tab-keys");
            if (!st) return 1;
            char *js = nx_deepai_load_state(st);
            if (!js) { printf("ERROR: no state at %s\n", st); return 1; }
            nx_deepai_dump_keys(js, stdout);
            free(js);
        } else if (strcmp(cmd, "threads") == 0) {
            const char *db = flag(argc, argv, "--db");
            if (has_flag(argc, argv, "--list")) {
                return nx_threads_list(db, stdout, has_flag(argc, argv, "--deleted")) == 0 ? 0 : 1;
            }
            const char *del = flag(argc, argv, "--delete");
            if (del && *del) return nx_threads_delete(db, del, stdout) == 0 ? 0 : 1;
            int within = 600;
            const char *w = flag(argc, argv, "--within");
            if (w) within = atoi(w);
            int apply = has_flag(argc, argv, "--apply");
            char protect[8192] = {0};
            char *st = nx_deepai_load_state(NULL);
            if (st) {
                nx_json_t *root = nx_json_parse(st, strlen(st));
                if (root) {
                    const nx_json_t *sn = nx_json_get(root, "state");
                    const nx_json_t *tb = nx_json_get(sn ? sn : root, "tabs");
                    if (tb && tb->type == NX_JSON_ARR) {
                        size_t o = 0;
                        for (size_t i = 0; i < tb->n; i++) {
                            const nx_json_t *tg = nx_json_get(nx_json_at(tb, i), "target");
                            const nx_json_t *ref = tg ? nx_json_get(tg, "threadRef") : NULL;
                            const char *th = ref ? nx_json_str(nx_json_get(ref, "threadId")) : NULL;
                            if (!th) continue;
                            size_t n = strlen(th);
                            if (o + n + 2 >= sizeof(protect)) break;
                            if (o) protect[o++] = ',';
                            memcpy(protect + o, th, n); o += n;
                        }
                    }
                    nx_json_free(root);
                }
                free(st);
            }
            int rc = nx_threads_dups(db, stdout, within, apply, protect);
            return rc == 0 ? 0 : 1;
        } else if (strcmp(cmd, "aefix") == 0) {
            /* ae の浅く並列な 1 往復分析。変更しない。
               事実の入口は 2 つ: --facts (1 行 3 列の TSV) と --app
               (fork の所在だけを stat で確かめる。中身の判定は
               fix --path の既存経路が持つのでここでは作らない)。 */
            const char *app = flag(argc, argv, "--app");
            const char *ffile = flag(argc, argv, "--facts");
            const char *rstr = flag(argc, argv, "--rounds");
            const int rounds = (rstr && *rstr) ? atoi(rstr) : 8;
            std::vector<std::string> owned;
            std::vector<nx_aefix_fact_t> facts;
            auto push_fact = [&](const std::string &k, const std::string &kk,
                                 const std::string &v) {
                owned.push_back(k); owned.push_back(kk); owned.push_back(v);
            };
            if (app && *app) {
                struct stat st;
                const int has_fork = stat(app, &st) == 0;
                std::string lib = std::string(app) +
                    "/Contents/Frameworks/AfterFXLib.framework/Versions/A/AfterFXLib";
                const int has_lib = stat(lib.c_str(), &st) == 0;
                push_fact("fs.app", "fork", has_fork ? "1" : "0");
                push_fact("fs.bin", "lib", has_lib ? "1" : "0");
            }
            if (ffile && *ffile) {
                FILE *fp = fopen(ffile, "r");
                if (!fp) { printf("aefix: 事実を読めない: %s\n", ffile); return 1; }
                char line[8192];
                while (fgets(line, sizeof line, fp)) {
                    char *k1 = line, *k2 = strchr(line, '\t');
                    if (!k2) continue;
                    *k2 = 0; char *k3 = strchr(k2 + 1, '\t');
                    if (!k3) continue;
                    *k3 = 0; char *nl = strchr(k3 + 1, '\n');
                    if (nl) *nl = 0;
                    push_fact(k1, k2 + 1, k3 + 1);
                }
                fclose(fp);
            }
            /* push_fact が owned を伸ばすので、fact は全部そろってから組む。 */
            facts.reserve(owned.size() / 3);
            for (size_t i = 0; i + 2 < owned.size(); i += 3)
                facts.push_back(nx_aefix_fact_t{ owned[i].c_str(),
                                                 owned[i + 1].c_str(),
                                                 owned[i + 2].c_str() });
            const nx_aefix_check_t *checks = NULL;
            const char *const *guide = NULL;
            const size_t n = nx_case_ae_list(&checks, &guide);
            const int rc = nx_aefix_run(checks, n, guide, n,
                                        facts.data(), facts.size(), rounds, stdout);
            return rc == 0 ? 0 : 1;
        } else if (strcmp(cmd, "advise-proc") == 0) {
            const char *st = flag(argc, argv, "--state");
            int apply = has_flag(argc, argv, "--apply");
            if (!apply) return nx_advisor_derive(st, stdout) == 0 ? 0 : 1;
            nx_advisor_derive(st, stdout);
            char *raw = nx_deepai_load_state(st);
            if (!raw) { printf("advise-proc: 状態を読めない\n"); return 1; }
            char *fixed = NULL;
            int nfix = 0;
            if (nx_deepai_normalize_ids_json(raw, strlen(raw), &fixed, &nfix, stdout) != 0 || !fixed) {
                free(raw);
                printf("advise-proc: 正規化できない\n");
                return 1;
            }
            free(raw);
            printf("STEP normalize: %d\n", nfix);
            int rc = 0;
            {
                char *deduped = NULL;
                int nd = 0;
                if (nx_deepai_dedupe_kindred_json(fixed, strlen(fixed), &deduped, &nd, stdout) == 0 && deduped) {
                    printf("STEP dedupe: %d\n", nd);
                    free(fixed);
                    fixed = deduped;
                    nfix += nd;
                }
            }
            if (nfix > 0) {
                rc = write_fixed_to_leveldb(st, NULL, fixed, 1);
                nx_appfix_profile_t prof = *nx_appfix_default_profile();
                char dirbuf[4096];
                snprintf(dirbuf, sizeof(dirbuf), "%s", st);
                NSFileManager *dfm = [NSFileManager defaultManager];
                BOOL isd = NO;
                [dfm fileExistsAtPath:[NSString stringWithUTF8String:st] isDirectory:&isd];
                if (!isd) { char *sl = strrchr(dirbuf, '/'); if (sl) *sl = 0; }
                prof.key = NULL;
                nx_appfix_apply(&prof, fixed, strlen(fixed), stdout);
            }
            free(fixed);
            printf("RE-DERIVE\n");
            nx_advisor_derive(st, stdout);
            return rc == 0 ? 0 : 1;
        } else if (strcmp(cmd, "ui-scan") == 0) {
            const char *p = flag(argc, argv, "--path");
            const char *d = flag(argc, argv, "--dir");
            const char *inc = flag(argc, argv, "--include");
            const char *ds = flag(argc, argv, "--depth");
            return nx_ui_scan(p, d, ds ? atoi(ds) : 6, inc, stdout);
        } else if (strcmp(cmd, "ui-flow") == 0) {
            const char *d = flag(argc, argv, "--dir");
            const char *a = flag(argc, argv, "--app");
            const char *act = flag(argc, argv, "--action");
            const char *m = flag(argc, argv, "--match");
            const char *f = flag(argc, argv, "--format");
            const char *k = flag(argc, argv, "--kind");
            const char *nsf = flag(argc, argv, "--ns");
            const char *ds = flag(argc, argv, "--depth");
            return nx_ui_flow(d, a, act, m, f, k, nsf, ds ? atoi(ds) : 6, stdout);
        } else if (strcmp(cmd, "delta") == 0) {
            const char *fa = nullptr, *fb = nullptr;
            bool bits = false, stale = false, lines = false;
            for (int i = 2; i < argc; i++) {
                if (strcmp(argv[i], "--bits") == 0) { bits = true; continue; }
                if (strcmp(argv[i], "--stale") == 0) { stale = true; continue; }
                if (strcmp(argv[i], "--lines") == 0) { lines = true; continue; }
                if (argv[i][0] == '-') continue;
                if (!fa) { fa = argv[i]; continue; }
                if (!fb) { fb = argv[i]; continue; }
            }
            if (!fa || !fb) { fprintf(stderr, "delta: 2 つのファイルが要る\n"); return 2; }
            FILE *x = fopen(fa, "rb"), *y = fopen(fb, "rb");
            if (!x || !y) { if (x) fclose(x); if (y) fclose(y); fprintf(stderr, "delta: 開けない\n"); return 2; }
            std::string A, B; char buf[65536]; size_t got;
            while ((got = fread(buf, 1, sizeof buf, x)) > 0) A.append(buf, got);
            while ((got = fread(buf, 1, sizeof buf, y)) > 0) B.append(buf, got);
            fclose(x); fclose(y);
            if (bits) return nx_delta_bits((const unsigned char *)A.data(), A.size(),
                                           (const unsigned char *)B.data(), B.size(), stdout);
            if (lines) return nx_delta_lines(A.data(), A.size(), B.data(), B.size(), stdout);
            if (stale) return nx_stale_impact((const unsigned char *)A.data(), A.size(),
                                              (const unsigned char *)B.data(), B.size(), stdout);
            return nx_delta_bytes((const unsigned char *)A.data(), A.size(),
                                  (const unsigned char *)B.data(), B.size(), stdout);
        } else if (strcmp(cmd, "give") == 0) {
            const char *req = nullptr, *dir = nullptr;
            for (int i = 2; i < argc; i++) {
                if ((strcmp(argv[i], "--to") == 0 || strcmp(argv[i], "--dir") == 0) && i + 1 < argc) { dir = argv[++i]; continue; }
                if (argv[i][0] == '-') continue;
                if (!req) { req = argv[i]; continue; }
                if (!dir) { dir = argv[i]; continue; }
            }
            return nx_give(req, dir, stdout);
        } else if (strcmp(cmd, "desk-dump") == 0) {
            const char *const open[] = {};
            return nx_tplcpp_desk(open, 0, flag(argc, argv, "--ns"), stdout);
        } else if (strcmp(cmd, "cmd") == 0) {
            /* cpp 風の 1 行を実行する。'--' は使わない。
               --line は 1 行、--file は 1 行 1 コマンドのファイル。
               実行は既存の dispatch をそのまま呼ぶ (新しい実行器を作らない)。 */
            const char *lineArg = flag(argc, argv, "--line");
            const char *fileArg = flag(argc, argv, "--file");
            if (lineArg) return nx_cmd_run(lineArg, stdout, stdout);
            if (fileArg) return nx_cmd_file(fileArg, stdout, stdout);
            fprintf(stderr, "cmd: --line か --file が要る\n");
            return 2;
        } else if (strcmp(cmd, "vibe") == 0) {
            /* 要件は人が書く (--spec / --example)。手順を組むのは neodax。
               外部モデルは呼ばない。同じ要件からは同じ手順が出る。
               --spec は文字列でもファイルでもよい。 */
            nx_vibe_t v;
            std::memset(&v, 0, sizeof(v));
            const char *specArg = flag(argc, argv, "--spec");
            std::string specText;
            bool spec_from_file = false;
            if (specArg) {
                FILE *sf = fopen(specArg, "rb");
                if (sf) {
                    char b[8192];
                    size_t got;
                    while ((got = fread(b, 1, sizeof b, sf)) > 0) specText.append(b, got);
                    fclose(sf);
                    spec_from_file = true;
                    v.spec = specText.c_str();
                } else {
                    specText = specArg;
                    v.spec = specText.c_str();
                }
            }
            v.ns = flag(argc, argv, "--ns");
            v.out = flag(argc, argv, "--out");
            v.allow_auto = flag(argc, argv, "--allow-auto") != NULL;
            std::vector<const char *> statePairs, writePaths;
            for (int i = 2; i + 1 < argc; i++) {
                if (strcmp(argv[i], "--state") == 0) statePairs.push_back(argv[i + 1]);
                else if (strcmp(argv[i], "--writable") == 0) writePaths.push_back(argv[i + 1]);
            }
            v.state_pairs = statePairs.data();
            v.n_state_pairs = statePairs.size();
            v.writable = writePaths.data();
            v.n_writable = writePaths.size();
            v.flow = flag(argc, argv, "--flow");

            /* --list は表を出すだけ。要件は要らない。
               値を持たないので has_flag で見る (flag は次の語を要求する)。 */
            if (has_flag(argc, argv, "--list")) return nx_vibe_wf_list(stdout);
            if (!v.spec) { fprintf(stderr, "vibe: --spec required\n"); return 2; }

            /* 案 (アイデア) はビルドと無関係な資料。作る・判定する・
               取り込む、で段を分ける。取り込むかどうかは判定が決める。 */
            const char *draftArg = flag(argc, argv, "--draft");
            const char *judgeArg = flag(argc, argv, "--judge");
            const char *adoptArg = flag(argc, argv, "--adopt");
            if (draftArg) return nx_vibe_wf_draft(&v, flag(argc, argv, "--workflow"), draftArg, stdout);
            if (judgeArg) return nx_vibe_wf_judge(&v, flag(argc, argv, "--workflow"), judgeArg, stdout);
            if (adoptArg) return nx_vibe_wf_adopt(&v, flag(argc, argv, "--workflow"), adoptArg, stdout);

            /* 自然言語の spec は llm と同じ essay 経路へ委譲する。
               構造化 spec と明示された --workflow は従来の vibe を使う。 */
            if (!nx_vibe_spec_is_structured(specText) && !flag(argc, argv, "--workflow"))
                return nx_vibe_essay_command(specArg, spec_from_file, v.out);

            /* どのワークフローで組むか。名前と版の判定は
               nx_vibe_wf_find だけが持つ (if 連鎖を書かない)。
               --wf-version 0 はその名前の最新 (取り込んだ版も含む)。 */
            const char *wfArg = flag(argc, argv, "--workflow");
            const char *wfVerArg = flag(argc, argv, "--wf-version");
            const int wfVer = wfVerArg ? atoi(wfVerArg) : 0;
            if (wfVer < 0) { fprintf(stderr, "vibe: --wf-version は 0 以上\n"); return 2; }

            const nx_vibe_wf_ent_t *wf = nx_vibe_wf_find(wfArg, wfVer);
            if (!wf) {
                fprintf(stderr, "vibe: 未知のワークフロー %s (版 %d)\n",
                        wfArg ? wfArg : "the1", wfVer);
                return 2;
            }
            v.workflow = nx_vibe_wf_parse(wf->name);
            v.wf_version = wf->version;
            v.wf_path = wf->path;
            return wf->analyze(&v, stdout);
        } else if (strcmp(cmd, "norm") == 0) {
            /* 自然な入力を正規形に寄せる。辞書はデータ (tools/norm/dict.tsv)。
               正規化した結果を vibe --spec に渡せる形で出す。 */
            const char *file = flag(argc, argv, "--file");
            if (!file) { fprintf(stderr, "norm: --file <input> が要る\n"); return 2; }
            const char *dict = flag(argc, argv, "--dict");
            if (!dict) dict = "tools/norm/dict.tsv";
            nxnorm::Dict d = nxnorm::load_dict(dict);
            std::ifstream in(file);
            if (!in) { fprintf(stderr, "norm: cannot open %s\n", file); return 1; }
            std::stringstream ss; ss << in.rdbuf();
            std::string out = nxnorm::normalize_text(d, ss.str());
            /* セルフチェック: 正規化後も neodax が読める形かを数える。
               読めない行が残っていれば要確認 (重い検証は入れない)。 */
            int ok = 0, ng = 0;
            {
                std::istringstream chk(out);
                std::string l;
                while (std::getline(chk, l))
                    if (nxnorm::readable(l)) ok++; else ng++;
            }
            fprintf(stderr, "norm: 読める %d 行 / 要確認 %d 行\n", ok, ng);
            const char *outPath = flag(argc, argv, "--out");
            if (outPath) {
                std::ofstream f(outPath);
                if (!f) { fprintf(stderr, "norm: cannot write %s\n", outPath); return 1; }
                f << out;
                printf("norm: wrote %s\n", outPath);
            } else {
                fputs(out.c_str(), stdout);
            }
            return 0;
        } else if (strcmp(cmd, "video") == 0) {
            return nx_video_scrape_command(argc, argv, stdout);
        } else if (strcmp(cmd, "web-scrape") == 0) {
            return nx_web_scrape_command(argc, argv, stdout);
        } else if (strcmp(cmd, "browser-cookie") == 0) {
            return nx_browser_cookie_command(argc, argv, stdout);
        } else if (strcmp(cmd, "view") == 0) {
            /* emulator が載せる view を読み、widget 列を TSV で出す。
               種類は nx_view が拡張子で判定する (呼ぶ側で決めない)。 */
            const char *file = flag(argc, argv, "--file");
            if (!file) { fprintf(stderr, "view: --file <path> が要る\n"); return 2; }
            std::vector<nxview::Widget> ws;
            std::string err;
            const bool is_pdf = nxview::kind_from_path(file) == nxview::Kind::Pdf;
            nxview::PdfAnalysis pdf;
            if (!nxview::load(file, ws, err, is_pdf ? &pdf : nullptr)) {
                fprintf(stderr, "view: %s\n", err.c_str());
                return 1;
            }
            printf("KIND\t%s\n", nxview::kind_name(nxview::kind_from_path(file)));
            /* TSV の1行を保つため、PDF の本文中の制御文字はエスケープする。 */
            auto tsv = [](const std::string &s) {
                std::string r;
                for (char c : s) {
                    if (c == '\\') r += "\\\\";
                    else if (c == '\n') r += "\\n";
                    else if (c == '\r') r += "\\r";
                    else if (c == '\t') r += "\\t";
                    else r += c;
                }
                return r;
            };
            if (is_pdf) {
                std::size_t characters = 0;
                for (const nxview::PdfPage &page : pdf.pages) characters += page.characters;
                printf("PDF\tpages=%zu\ttitle=%s\tcharacters=%zu\n",
                       pdf.pages.size(), tsv(pdf.title.empty() ? "-" : pdf.title).c_str(),
                       characters);
                for (const nxview::PdfPage &page : pdf.pages)
                    printf("PAGE\t%zu\t%.0f\t%.0f\t%zu\n", page.number,
                           page.width, page.height, page.characters);
                if (has_flag(argc, argv, "--text")) {
                    for (const nxview::PdfPage &page : pdf.pages)
                        printf("TEXT\t%zu\t%s\n", page.number, tsv(page.text).c_str());
                }
            }
            for (const nxview::Widget &w : ws) {
                const std::string text = is_pdf ? tsv(w.text) : w.text;
                printf("W\t%s\t%.0f\t%.0f\t%.0f\t%.0f\t%s\n",
                       w.name.c_str(), w.x, w.y, w.w, w.h, text.c_str());
            }
            return 0;
        } else if (strcmp(cmd, "llm") == 0) {
            return nx_llm_command(argc, argv, stdout);
        } else if (strcmp(cmd, "readtree") == 0) {
            /* webfetch/index/ローカル文脈を探索木にして読み順文章を出す (hex既定) */
            const char *q = flag(argc, argv, "--query");
            if (!q) {
                for (int i=2;i<argc;i++) if (argv[i][0] != '-') { q = argv[i]; break; }
            }
            if (!q) { fprintf(stderr, "readtree: --query <語> が要る\n"); return 2; }
            const char *bin = "kotoba-explore-llm/readtree";
            std::vector<char*> av;
            av.push_back((char*)bin);
            av.push_back((char*)q);
            const char *pass[] = {"--index","--file","--dir","--plan","--nx-same","--limit","--offset","--exclude-source","--include-source","--out",NULL};
            for (int p=0; pass[p]; ++p) {
                const char *v = flag(argc, argv, pass[p]);
                if (v) { av.push_back((char*)pass[p]); av.push_back((char*)v); }
            }
            if (has_flag(argc, argv, "--hex")) av.push_back((char*)"--hex");
            if (has_flag(argc, argv, "--dec")) av.push_back((char*)"--dec");
            av.push_back(NULL);
            pid_t pid = fork();
            if (pid == 0) { execv(bin, av.data()); execvp(bin, av.data()); _exit(127); }
            if (pid < 0) { perror("fork"); return 1; }
            int st = 0; waitpid(pid, &st, 0);
            return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
        } else if (strcmp(cmd, "jump") == 0) {
            /* 実 HTML 例 → 文字サイズの事実 → ジャンプ率 → 部品付き SVG。
               抽出と報告の実体は plan/nx_jump.cpp が 1 か所で持つ。 */
            const char *file = flag(argc, argv, "--file");
            if (!file) {
                fprintf(stderr, "jump: --file <html> が要る (実例 1 枚を渡す)\n");
                return 2;
            }
            std::string err;
            const char *tsv = flag(argc, argv, "--tsv");
            int n = nx_jump_extract(file, tsv, err);
            if (n <= 0) {
                fprintf(stderr, "jump: %s\n", err.c_str());
                return 1;
            }
            const char *svg = flag(argc, argv, "--out");
            int rc = nx_jump_report(file, svg, stdout, err);
            if (rc != 0) {
                fprintf(stderr, "jump: %s\n", err.c_str());
                return rc;
            }
            if (svg) printf("svg: %s\n", svg);
            return 0;
        } else if (strcmp(cmd, "tpl-cpp") == 0) {
            nx_tpl_graph_t g;
            const char *dir = flag(argc, argv, "--dir");
            nx_tpl_src_kind_t sk = NX_TPL_SRC_NONE;
            if (nx_tplcpp_open(dir, &g, &sk) != 0) {
                printf("no templates (src: %s)\n",
                       dir ? dir : nx_tplcpp_default_dir());
                return 1;
            }
            printf("# 入力: %s (%s)\n", dir ? dir : nx_tplcpp_default_dir(),
                   nx_tplcpp_kind_name(sk));
            nx_tplcpp_dump(&g, stdout);
            /* --out が宣言されているのに処理する枝が無く、指名しても
               空ファイルが作られるだけだった。ここで実際に書く。 */
            /* ここで g を解放してはいけない。--svg / --record も同じ g を読む。
               先に解放すると、その後の出力が空になる (順序の誤り)。 */
            const char *outCpp = flag(argc, argv, "--out");
            const char *nsCpp = flag(argc, argv, "--ns");
            int rc2 = 0;
            if (outCpp) {
                rc2 = nx_tplcpp_export(dir, nsCpp, outCpp, stdout);
                if (rc2 != 0) fprintf(stderr, "tpl-cpp: cannot write: %s\n", outCpp);
                else printf("wrote %s\n", outCpp);
            }
            const char *svg = flag(argc, argv, "--svg");
            if (svg) nx_tplcpp_svg(&g, svg, stdout);
            const char *rec = flag(argc, argv, "--record");
            if (rec) nx_tplcpp_record(&g, rec, !has_flag(argc, argv, "--ng"), stdout);
            const char *cpp_out = flag(argc, argv, "--cpp");
            if (cpp_out) {
                FILE *cf = fopen(cpp_out, "wb");
                if (!cf) { printf("--cpp: 書けない (%s)\n", cpp_out); nx_tplcpp_free(&g); return 2; }
                nx_tplcpp_emit_cpp(&g, flag(argc, argv, "--ns"), cf);
                fclose(cf);
                printf("cpp: %s\n", cpp_out);
            }
            nx_tplcpp_free(&g);
            if (rc2 != 0) return 1;
            return 0;
        } else if (strcmp(cmd, "probe") == 0) {
            const char *app = flag(argc, argv, "--app");
            const char *js =
                "(function(){const r={href:location.href,origin:location.origin,"
                "base:document.baseURI,scripts:[],res:[],ls:[]};"
                "try{document.querySelectorAll('script[src]').forEach(s=>r.scripts.push(s.src));}catch(e){}"
                "try{performance.getEntriesByType('resource').forEach(e=>r.res.push(e.name));}catch(e){}"
                "try{for(let i=0;i<localStorage.length;i++){const k=localStorage.key(i);if(k)r.ls.push(k);}}catch(e){}"
                "return JSON.stringify(r)})()";
            nx_renderer_opts_t ro;
            memset(&ro, 0, sizeof(ro));
            ro.inspect.app_name = app ? app : "DeepAI Code";
            ro.inspect.port = 9229;
            ro.window_index = 0;
            return nx_renderer_eval_js(&ro, js, stdout) == 0 ? 0 : 1;
        } else if (strcmp(cmd, "asar") == 0) {
            const char *f = flag(argc, argv, "--file");
            const char *g = flag(argc, argv, "--grep");
            const char *find = flag(argc, argv, "--find");
            const char *extract = flag(argc, argv, "--extract");
            const char *out = flag(argc, argv, "--out");
            const char *ctxs = flag(argc, argv, "--context");
            const char *lims = flag(argc, argv, "--limit");
            int ctx = ctxs ? atoi(ctxs) : 1;
            int lim = lims ? atoi(lims) : 40;
            if (!f) { fprintf(stderr, "asar: --file required\n"); return 1; }
            nx_asar_t *a = nx_asar_open(f);
            if (!a) { printf("asar: not an archive: %s\n", f); return 1; }
            if (extract && *extract) {
                const nx_asar_entry_t *e = nx_asar_find(a, extract);
                if (!e) { printf("asar: entry not found: %s\n", extract); nx_asar_free(a); return 1; }
                char *txt = nx_asar_read_text(a, e);
                if (!txt) { printf("asar: cannot read: %s\n", e->path); nx_asar_free(a); return 1; }
                if (out && *out) {
                    FILE *fp = fopen(out, "wb");
                    if (!fp) { printf("asar: cannot write: %s\n", out); free(txt); nx_asar_free(a); return 1; }
                    fwrite(txt, 1, e->size, fp);
                    fclose(fp);
                    printf("%s -> %s (%zu bytes)\n", e->path, out, e->size);
                } else {
                    fwrite(txt, 1, e->size, stdout);
                }
                free(txt);
                nx_asar_free(a);
                return 0;
            }
            if (!find || !*find) {
                printf("ENTRIES\t%zu\n", a->n_entries);
                for (size_t i = 0; i < a->n_entries; i++) {
                    const char *p = a->entries[i].path;
                    if (g && *g && !strstr(p, g)) continue;
                    printf("%s\t%zu\n", p, a->entries[i].size);
                }
                nx_asar_free(a);
            } else {
                int hits = 0;
                for (size_t i = 0; i < a->n_entries && hits < lim; i++) {
                    const char *p = a->entries[i].path;
                    if (g && *g && !strstr(p, g)) continue;
                    if (!strstr(p, ".js") && !strstr(p, ".mjs") &&
                        !strstr(p, ".cjs") && !strstr(p, ".json")) continue;
                    char *txt = nx_asar_read_text(a, &a->entries[i]);
                    if (!txt) continue;
                    char *line = txt;
                    int no = 1;
                    while (line && *line && hits < lim) {
                        char *nl = strchr(line, '\n');
                        size_t len = nl ? (size_t)(nl - line) : strlen(line);
                        char keep = line[len];
                        line[len] = 0;
                        if (strstr(line, find)) {
                            const char *hit = strstr(line, find);
                            int win = ctxs ? atoi(ctxs) : 120;
                            long left = (long)(hit - line);
                            const char *s = line + (left > win ? left - win : 0);
                            int room = win * 2 + (int)strlen(find) + 1;
                            printf("%s:%d\t%.*s\n", p, no, room, s);
                            hits++;
                        }
                        line[len] = keep;
                        if (!nl) break;
                        line = nl + 1;
                        no++;
                    }
                    free(txt);
                }
                printf("HITS\t%d\n", hits);
                nx_asar_free(a);
            }
        } else if (strcmp(cmd, "close") == 0) {
            const char *st = flag(argc, argv, "--state");
            const char *id = flag(argc, argv, "--id");
            if (!id) { fprintf(stderr, "close: --id required\n"); return 1; }
            st = state_or_default(st, "close");
            if (!st) return 1;
            return nx_deepai_remove_tab_path(st, id, stdout);
        } else if (strcmp(cmd, "steer") == 0) {
            const char *app = flag(argc, argv, "--app");
            const char *js =
                "(function(){const o={key:'Enter',code:'Enter',keyCode:13,which:13,"
                "metaKey:true,shiftKey:true,bubbles:true,cancelable:true};"
                "const e=new KeyboardEvent('keydown',o);"
                "const t=document.activeElement||document.body||document;"
                "t.dispatchEvent(e);"
                "return JSON.stringify({sent:!e.defaultPrevented,trusted:e.isTrusted});})()";
            nx_renderer_opts_t ro;
            memset(&ro, 0, sizeof(ro));
            ro.inspect.app_name = app ? app : "DeepAI Code";
            ro.inspect.port = 9229;
            ro.window_index = 0;
            return nx_renderer_eval_js(&ro, js, stdout) == 0 ? 0 : 1;
        } else if (strcmp(cmd, "delete") == 0) {
            const char *st = flag(argc, argv, "--state");
            const char *id = flag(argc, argv, "--id");
            st = state_or_default(st, "delete");
            if (!st) return 1;
            if (has_flag(argc, argv, "--all-stale")) {
                cmd_delete_stale(st, flag(argc, argv, "--app"),
                                 flag(argc, argv, "--store"), flag(argc, argv, "--key"),
                                 has_flag(argc, argv, "--live"),
                                 has_flag(argc, argv, "--force"));
                return 0;
            }
            if (!id) { fprintf(stderr, "delete: --id required\n"); return 1; }
            cmd_delete(st, id, flag(argc, argv, "--app"),
                       flag(argc, argv, "--store"), flag(argc, argv, "--key"),
                       has_flag(argc, argv, "--live"),
                       has_flag(argc, argv, "--no-store-sync"),
                       has_flag(argc, argv, "--force"));
        } else if (strcmp(cmd, "plan") == 0) {
            const char *rev = flag(argc, argv, "--commit");
            if (rev || has_flag(argc, argv, "--commit")) {
                int rc = nx_plan_analyze_commit(rev ? rev : "HEAD", stdout);
                if (rc == 2) { /* エラー時は自動で repair に流す（確認プロセスなし） */
                    std::fprintf(stderr, "plan: error -> auto repair\n");
                    const char *st2 = flag(argc, argv, "--state");
                    st2 = state_or_default(st2, "repair");
                    if (st2) return nx_plan_repair(st2, stdout) == 0 ? 0 : 1;
                }
                return rc == 0 ? 0 : 1;
            }
            const char *st = flag(argc, argv, "--state");
            st = state_or_default(st, "plan");
            if (!st) return 1;
            return nx_plan_analyze_store(st, stdout) == 0 ? 0 : 1;
        } else if (strcmp(cmd, "case") == 0) {
            const char *path = flag(argc, argv, "--path");
            const char *kind = flag(argc, argv, "--kind");
            const char *nm = flag(argc, argv, "--case");
            if (!path) { fprintf(stderr, "case: --path required\n"); return 1; }
            return nx_plan_analyze_case(kind ? kind : "app", path, nm, stdout) == 0 ? 0 : 1;
        } else if (strcmp(cmd, "recipe") == 0) {
            const char *path = flag(argc, argv, "--path");
            const char *o = flag(argc, argv, "-o");
            if (!path) { fprintf(stderr, "recipe: --path required\n"); return 1; }
            return nx_recipe_build(path, flag(argc, argv, "--target"), o, stdout);
        } else if (strcmp(cmd, "recipe-show") == 0) {
            const char *f = flag(argc, argv, "--file");
            if (!f) { fprintf(stderr, "recipe-show: --file required\n"); return 1; }
            return nx_recipe_show(f, stdout);
        } else if (strcmp(cmd, "recipe-run") == 0) {
            const char *f = flag(argc, argv, "--file");
            if (!f) { fprintf(stderr, "recipe-run: --file required\n"); return 1; }
            const char *u = flag(argc, argv, "--upto");
            return nx_recipe_run(f, has_flag(argc, argv, "--apply"),
                                 u ? atoi(u) : 0, stdout);
        } else if (strcmp(cmd, "search") == 0) {
            const char *path = flag(argc, argv, "--path");
            const char *sym = flag(argc, argv, "--symbol");
            if (!path || !sym) { fprintf(stderr, "search: --path --symbol required\n"); return 1; }
            const char *pm = flag(argc, argv, "--probe-ms");
            return nx_strategy_search(path, sym, has_flag(argc, argv, "--apply"),
                                      pm ? atoi(pm) : 0, stdout);
        } else if (strcmp(cmd, "strategy-memory") == 0) {
            const char *ra = flag(argc, argv, "--record-app");
            const char *rs = flag(argc, argv, "--record-symbol");
            const char *rb = flag(argc, argv, "--record-branch");
            const char *ro = flag(argc, argv, "--record-ok");
            if (ra && rs && rb && ro) {
                int pruned = nx_strategy_record(ra, rs, rb, atoi(ro) != 0);
                printf("recorded %s ok=%s pruned=%d\n", rb, ro, pruned);
                return 0;
            }
            return nx_strategy_stats_show(stdout);
        } else if (strcmp(cmd, "cut") == 0) {
            const char *app = flag(argc, argv, "--path");
            const char *sym = flag(argc, argv, "--symbol");
            if (!app || !sym) { fprintf(stderr, "cut: --path --symbol required\n"); return 1; }
            if (has_flag(argc, argv, "--abort")) return nx_cut_abort(app, sym, stdout);
            if (has_flag(argc, argv, "--step")) return nx_cut_step_cmd(app, sym, stdout);
            return nx_cut(app, sym, has_flag(argc, argv, "--apply"), stdout);
        } else if (strcmp(cmd, "cut-status") == 0) {
            return nx_cut_status(stdout);
        } else if (strcmp(cmd, "templates") == 0) {
            return nx_template_list(stdout);
        } else if (strcmp(cmd, "app") == 0) {
            const char *p = flag(argc, argv, "--path");
            return p ? nx_app_show_path(p, stdout) : nx_app_show(stdout);
        } else if (strcmp(cmd, "app-analyze") == 0) {
            const char *p = flag(argc, argv, "--path");
            return p ? nx_app_analyze_path(p, has_flag(argc, argv, "--fix"), stdout)
                     : nx_app_analyze(has_flag(argc, argv, "--fix"), stdout);
        } else if (strcmp(cmd, "apps") == 0) {
            return nx_app_list(stdout);
        } else if (strcmp(cmd, "best") == 0) {
            const char *p = flag(argc, argv, "--path");
            if (!p) { fprintf(stderr, "best: --path required\n"); return 1; }
            return nx_bestfix(p, flag(argc, argv, "--kind"),
                              has_flag(argc, argv, "--apply"), stdout);
        } else if (strcmp(cmd, "kill") == 0) {
            const char *m = flag(argc, argv, "--match");
            if (!m || !*m) m = ".neodax-work";
            char c[512];
            snprintf(c, sizeof c, "pkill -KILL -f '%s' 2>/dev/null", m);
            int rc = system(c);
            printf("kill -9 -f '%s' rc=%d\n", m, rc);
            return 0;
        } else if (strcmp(cmd, "node-new") == 0) {
            return nx_ui_node_new(flag(argc, argv, "--dir"), flag(argc, argv, "--app"),
                                  flag(argc, argv, "--kind"), flag(argc, argv, "--key"),
                                  flag(argc, argv, "--label"), stdout);
        } else if (strcmp(cmd, "node-set") == 0) {
            return nx_ui_node_set(flag(argc, argv, "--dir"), flag(argc, argv, "--app"),
                                  flag(argc, argv, "--kind"), flag(argc, argv, "--key"),
                                  flag(argc, argv, "--label"), stdout);
        } else if (strcmp(cmd, "node-link") == 0) {
            return nx_ui_node_link(flag(argc, argv, "--dir"), flag(argc, argv, "--app"),
                                   flag(argc, argv, "--from"), flag(argc, argv, "--kind"),
                                   flag(argc, argv, "--to"), stdout);
        } else if (strcmp(cmd, "node-rm") == 0) {
            return nx_ui_node_rm(flag(argc, argv, "--dir"), flag(argc, argv, "--app"),
                                 flag(argc, argv, "--key"),
                                 has_flag(argc, argv, "--cascade"), stdout);
        } else if (strcmp(cmd, "seek") == 0) {
            if (argc < 3) { fprintf(stderr, "seek: PATTERN required\n"); return 1; }
            const char *pattern = argv[2];
            const char *root = ".";
            for (int i = 3; i < argc; i++)
                if (argv[i][0] != '-') { root = argv[i]; break; }
            int flags = 0;
            if (has_flag(argc, argv, "--ignore-case")) flags |= 1;
            if (has_flag(argc, argv, "--regex")) flags |= 2;
            if (has_flag(argc, argv, "--binary")) flags |= 4;
            if (has_flag(argc, argv, "--files")) flags |= 8;
            if (has_flag(argc, argv, "--word")) flags |= 16;
            const char *inc = flag(argc, argv, "--include");
            const char *c = flag(argc, argv, "--context");
            const char *l = flag(argc, argv, "--limit");
            const char *t = flag(argc, argv, "--time");
            const bool kotoba = has_flag(argc, argv, "--kotoba");
            if (kotoba && has_flag(argc, argv, "--regex")) {
                fprintf(stderr, "seek: --kotoba と --regex は併用できません\n");
                return 2;
            }
            std::string normalized = pattern;
            if (kotoba) {
                /* kotoba の文節分割をそのまま検索語に適用する。 */
                normalized.clear();
                for (const auto &clause : morph::segment(pattern)) {
                    for (const auto &token : clause) {
                        if (!normalized.empty()) normalized += ' ';
                        normalized += token;
                    }
                }
                if (normalized.empty()) normalized = pattern;
            }
            return nx_seek(normalized.c_str(), root, inc, flags, c ? atoi(c) : 0,
                           l ? atoi(l) : 1000, t ? atoi(t) : 15000, stdout);
        } else if (strcmp(cmd, "exits") == 0) {
            const char *root = ".";
            for (int i = 2; i < argc; i++)
                if (argv[i][0] != '-') { root = argv[i]; break; }
            return nx_exit_sites(root, stdout);
        } else if (strcmp(cmd, "layers") == 0) {
            const char *root = ".";
            for (int i = 2; i < argc; i++)
                if (argv[i][0] != '-') { root = argv[i]; break; }
            return nx_layers_score(root, stdout);
        } else if (strcmp(cmd, "repair") == 0) {
            const char *st = flag(argc, argv, "--state");
            st = state_or_default(st, "repair");
            if (!st) return 1;
            return nx_plan_repair(st, stdout) == 0 ? 0 : 1;
        } else if (strcmp(cmd, "advise") == 0 || strcmp(cmd, "check") == 0) {
            const char *st = flag(argc, argv, "--state");
            st = state_or_default(st, "advise");
            if (!st) return 1;
            int count_only = has_flag(argc, argv, "--count") || strcmp(cmd, "check") == 0;
            if (count_only) {
                char *js = nx_deepai_load_state(st);
                if (!js) { printf("ERROR: no state at %s\n", st); return 1; }
                int n = nx_deepai_detect_json(js, strlen(js), stdout);
                printf("  [count] stuck surface tabs: %d\n", n);
                free(js);
                return 0;
            }
            char *js = nx_deepai_load_state(st);
            if (!js) { printf("ERROR: no state at %s\n", st); return 1; }
            int rc = nx_advise_tabs(st, js, flag(argc, argv, "--id"), stdout);
            free(js);
            return rc == 2 ? 1 : 0;
        } else if (strcmp(cmd, "fix") == 0) {
            const char *path = flag(argc, argv, "--path");
            if ((!path || !*path) && argc > 2 && argv[2][0] != '-') {
                if (access(argv[2], F_OK) != 0) {
                    fprintf(stderr, "fix: no such path: %s\n", argv[2]);
                    return 2;
                }
                path = argv[2];
            }
            if (path && *path) {
                return nx_fix_app(path, flag(argc, argv, "--target"),
                                  has_flag(argc, argv, "--apply"), stdout);
            }
            const char *st = flag(argc, argv, "--state");
            st = state_or_default(st, "fix");
            if (!st) return 1;
            nx_clean_opts_t o;
            nx_clean_opts_default(&o);
            o.live = has_flag(argc, argv, "--apply") &&
                     !has_flag(argc, argv, "--no-live");
            o.dry_run = !has_flag(argc, argv, "--apply") ||
                        has_flag(argc, argv, "--dry-run");
            o.app = flag(argc, argv, "--app");
            o.store = flag(argc, argv, "--store");
            o.key = flag(argc, argv, "--key");
            return nx_clean_state(st, &o, stdout);
        } else if (strcmp(cmd, "clean") == 0) {
            const char *st = flag(argc, argv, "--state");
            st = state_or_default(st, "clean");
            if (!st) return 1;
            nx_clean_opts_t o;
            nx_clean_opts_default(&o);
            o.live = !has_flag(argc, argv, "--no-live");
            o.dry_run = has_flag(argc, argv, "--dry-run");
            o.app = flag(argc, argv, "--app");
            o.store = flag(argc, argv, "--store");
            o.key = flag(argc, argv, "--key");
            return nx_clean_state(st, &o, stdout);
        } else if (strcmp(cmd, "splice") == 0) {
            const char *hdr = flag(argc, argv, "--header");
            if (hdr)
                return cmd_splice_fold(hdr, has_flag(argc, argv, "--show"),
                                       has_flag(argc, argv, "--bake"),
                                       has_flag(argc, argv, "--keep"));
            const char *st = flag(argc, argv, "--state");
            st = state_or_default(st, "splice");
            if (!st) return 1;
            return cmd_splice(st, flag(argc, argv, "--key"),
                              has_flag(argc, argv, "--show"),
                              has_flag(argc, argv, "--bake"),
                              has_flag(argc, argv, "--keep"));
        } else if (strcmp(cmd, "remind") == 0) {
            if (has_flag(argc, argv, "--list")) return nx_remind_list(stdout);
            const char *sv = flag(argc, argv, "--save");
            if (sv && *sv)
                return nx_remind_save(sv, flag(argc, argv, "--keys"), flag(argc, argv, "--body"),
                                      stdout);
            const char *ap = flag(argc, argv, "--apply");
            if (ap && *ap) { nx_remind_expand(ap, flag(argc, argv, "--keys"), stdout); return 0; }
            return nx_remind_list(stdout);
        } else if (strcmp(cmd, "baro") == 0) {
            const char *d = flag(argc, argv, "--dir");
            if (!d || !*d) { fprintf(stderr, "baro: --dir required\n"); return 2; }
            return nx_baro_dir(d, stdout);
        } else if (strcmp(cmd, "trace") == 0) {
            return cmd_trace(flag(argc, argv, "--dir"),
                             flag(argc, argv, "-o"), has_flag(argc, argv, "--show"),
                             has_flag(argc, argv, "--use-cut"),
                             flag(argc, argv, "--cpp"));
        } else if (strcmp(cmd, "resolve") == 0) {
            const char *st = flag(argc, argv, "--state");
            st = state_or_default(st, "resolve");
            if (!st) return 1;
            return cmd_resolve(st, flag(argc, argv, "--key"),
                               has_flag(argc, argv, "--apply"));
        } else if (strcmp(cmd, "node") == 0) {
            return cmd_node(argc, argv);
        } else if (strcmp(cmd, "project") == 0) {
            const char *path = flag(argc, argv, "--dir");
            if (has_flag(argc, argv, "--list")) return nx_project_list(stdout);
            if (has_flag(argc, argv, "--show")) {
                return nx_project_show(path, stdout);
            }
            char def[4096];
            if (!path || !*path) {
                const char *st = flag(argc, argv, "--state");
                st = state_or_default(st, "project");
                if (nx_project_default_path(st, def, sizeof def) != 0) {
                    printf("ERROR: path を決められない\n");
                    return 1;
                }
                path = def;
            }
            int cw = nx_project_can_write(path);
            printf("  [project] path=%s (%s)\n", path,
                   cw == 0 ? "既にある" : cw == 1 ? "作る" : "書けない");
            if (cw < 0) {
                printf("ERROR: ここには書けない: %s\n", path);
                return 1;
            }
            if (has_flag(argc, argv, "--dry-run")) {
                printf("  [project] --dry-run: 書かない\n");
                return 0;
            }
            const char *analysis = flag(argc, argv, "--analysis");
            std::string body;
            const char *src = "manual";
            if (analysis && *analysis) {
                body = analysis;
            } else {
                const char *run = flag(argc, argv, "--run");
                if (run && *run) {
                    std::vector<std::string> a;
                    std::string s(run);
                    size_t i = 0;
                    while (i < s.size()) {
                        while (i < s.size() && s[i] == ' ') i++;
                        size_t j = i;
                        while (j < s.size() && s[j] != ' ') j++;
                        if (j > i) a.push_back(s.substr(i, j - i));
                        i = j;
                    }
                    if (!a.empty()) {
                        nx::NodeResult r = nx::node::run(a);
                        body = r.out;
                        src = run;
                    }
                }
            }
            if (body.empty()) {
                printf("ERROR: 保存する分析が無い (--analysis か --run を渡す)\n");
                return 2;
            }
            return nx_project_save(path, src, body.c_str(), stdout) < 0 ? 1 : 0;
        } else if (strcmp(cmd, "arena") == 0) {
            const char *st = flag(argc, argv, "--state");
            st = state_or_default(st, "arena");
            if (!st) return 1;
            char *js = nx_deepai_load_state(st);
            if (!js) { printf("ERROR: no state at %s\n", st); return 1; }
            nx::ArenaConfig cfg;
            const char *lim = flag(argc, argv, "--limit");
            const char *dep = flag(argc, argv, "--depth");
            cfg.max_boards = lim ? atoi(lim) : 64;
            cfg.max_depth  = dep ? atoi(dep) : 8;
            cfg.max_frames = 32;
            cfg.templates  = 256;
            nx::ArenaResult r;
            int rc = nx::arena_run(js, flag(argc, argv, "--player-a"),
                                   flag(argc, argv, "--player-b"),
                                   cfg, &r, stdout);
            free(js);
            return rc;
        } else if (strcmp(cmd, "heal") == 0) {
            const char *st = flag(argc, argv, "--state");
            st = state_or_default(st, "heal");
            if (!st) return 1;
            nx_clean_opts_t o;
            nx_clean_opts_default(&o);
            o.live = 1;
            o.dry_run = has_flag(argc, argv, "--dry-run");
            o.app = flag(argc, argv, "--app");
            o.store = flag(argc, argv, "--store");
            o.key = flag(argc, argv, "--key");
            return nx_clean_state(st, &o, stdout);
        } else if (strcmp(cmd, "replay") == 0) {
            const char *st = flag(argc, argv, "--state");
            st = state_or_default(st, "replay");
            if (!st) return 1;
            cmd_replay(st, flag(argc, argv, "-o"));
        } else if (strcmp(cmd, "apply") == 0) {
            const char *st = flag(argc, argv, "--state");
            st = state_or_default(st, "apply");
            if (!st) return 1;
            if (has_flag(argc, argv, "--attach")) {
                cmd_attach(st, flag(argc, argv, "--app"),
                           flag(argc, argv, "--store"),
                           flag(argc, argv, "--key"),
                           flag(argc, argv, "--id"));
            } else {
                cmd_apply(st, flag(argc, argv, "--key"),
                          flag(argc, argv, "--id"),
                          has_flag(argc, argv, "--live"));
            }
        } else if (strcmp(cmd, "layout") == 0) {
            cmd_layout(flag(argc, argv, "--app"));
        } else if (strcmp(cmd, "baseline") == 0) {
            cmd_baseline(flag(argc, argv, "--app"), flag(argc, argv, "--store"),
                         flag(argc, argv, "--key"));
        } else if (strcmp(cmd, "stop") == 0) {
            cmd_stop(flag(argc, argv, "--app"), flag(argc, argv, "--store"),
                     flag(argc, argv, "--key"));
        } else if (strcmp(cmd, "simulate") == 0) {
            const char *st = flag(argc, argv, "--state");
            st = state_or_default(st, "simulate");
            if (!st) return 1;
            do_simulate(st, flag(argc, argv, "--asar"));
        } else if (strcmp(cmd, "spec") == 0) {
            return run_spec(argc, argv);
        } else if (strcmp(cmd, "gen") == 0) {
            return run_gen(argc, argv);
        } else if (strcmp(cmd, "pe") == 0) {
            return run_pe(argc, argv);
        } else if (strcmp(cmd, "pipeline") == 0) {
            return run_pipeline(argc, argv);
        } else if (strcmp(cmd, "serve") == 0) {
            cmd_serve();
        } else {
            usage();
            return 1;
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        /* 引数なしで起動されたら GUI。--gui でも GUI。 */
        if (argc < 2 || strcmp(argv[1], "--gui") == 0 || strcmp(argv[1], "-g") == 0)
            return run_gui();
        /* GUI が使う経路 (stdout 差し替え + 自動 --state) を CLI からも点検できる。
           GUI と同じ関数を通るので、ここが通れば GUI の実行も通る。 */
        /* 途中介入: コマンドを走らせながら出力を行ごとに中継する。 */
        if (strcmp(argv[1], "scope") == 0)
            return cmd_scope(argc, argv);
        if (strcmp(argv[1], "spawn") == 0)
            return cmd_spawn(argc, argv, 2);
        if (strcmp(argv[1], "jobs") == 0)
            return cmd_jobs(argc, argv);
        if (strcmp(argv[1], "vcap") == 0)
            return cmd_vcap(argc, argv);
        if (strcmp(argv[1], "live") == 0)
            return cmd_live(argc, argv);
        if (strcmp(argv[1], "self") == 0)
            return cmd_self(argc, argv);
        if (strcmp(argv[1], "run") == 0)
            return cmd_run(argc, argv, 2, has_flag(argc, argv, "--parallel"));
        if (strcmp(argv[1], "--selftest") == 0) {
            const char *lines[] = {"tabs", "advise", "check", "plan", "repair", NULL};
            for (int i = 0; lines[i]; i++) {
                char *out = NULL;
                int rc = nx_gui_exec(lines[i], &out);
                printf("== %s == rc=%d bytes=%ld\n", lines[i], rc,
                       out ? (long)strlen(out) : 0L);
                if (out) {
                    /* 先頭 3 行だけ見せる (点検用) */
                    int shown = 0;
                    for (char *q = out; *q && shown < 3; ) {
                        char *nl = strchr(q, '\n');
                        size_t len = nl ? (size_t)(nl - q) : strlen(q);
                        printf("   %.*s\n", (int)len, q);
                        shown++;
                        q = nl ? nl + 1 : q + len;
                    }
                    free(out);
                }
            }
            return 0;
        }
        /* [] 展開があれば、組み合わせごとに自分を起動する。
           --parallel で同時、--any で 1 つでも通れば成功。 */
        {
            const int par = has_flag(argc, argv, "--parallel");
            const int any_ok = has_flag(argc, argv, "--any");
            const int r = nx_dispatch_expanded(argc, argv, par, any_ok);
            if (r >= 0) return r;
        }
        /* C++-like syntax detection: first token is insert/link/remove or contains =, ->, ∥, (, ), {, } */
        {
            const char *first = argv[1];
            bool cpp_like = false;
            if (first) {
                if (strncmp(first, "insert", 6) == 0 ||
                    strncmp(first, "link", 4) == 0 ||
                    strncmp(first, "remove", 6) == 0) {
                    cpp_like = true;
                } else {
                    for (const char *p = first; *p; ++p) {
                        if (*p == '=' || *p == '(' || *p == ')' || *p == '{' || *p == '}') {
                            cpp_like = true; break;
                        }
                        if (*p == '-' && p[1] == '>') { cpp_like = true; break; }
                        if ((unsigned char)*p == 0xE2 && p[1] && p[2] &&
                            (unsigned char)p[1] == 0x88 && (unsigned char)p[2] == 0xA5) {
                            cpp_like = true; break; /* ∥ */
                        }
                    }
                }
            }
            if (cpp_like) {
                /* Reconstruct full line from argv[1..] */
                std::string line;
                for (int i = 1; i < argc; ++i) {
                    if (i > 1) line += ' ';
                    line += argv[i];
                }
                return nx_cmd_run(line.c_str(), stdout, stderr);
            }
        }
        return nx_cli_dispatch(argc, argv);
    }
}
