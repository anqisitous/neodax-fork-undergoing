// neodax_editor.mm — 「必要なノードだけ」を編集する独立 GUI。
//
// これは NeoDAX.app の一部ではない。gui/build.sh からも呼ばない。
// 使うときだけ `bash gui/editor/build.sh` で別バイナリを作る。
//
// 画面:
//   左  : 検索セル / 必要ノード一覧 / ファイル番号ボックス
//   中央: 必要ノードのセルを縦に直結したエディタ
//   右  : 元ファイル (行単位で選択・ドラッグできる)
//
// 操作:
//   - ノードをクリック → そのセルへ移動
//   - セル内で ↑/↓ → 隣のセルへ。関数/クラス名の内側で ←/→ の後なら
//     その定義ブロックのセルを上下に追加
//   - 追加セル内で Esc → そのセルを削除
//   - Ctrl+Enter → 右の元ファイルビューで現在行を開く
//   - 右の行を選択して中央へドラッグ → 元コードセルを追加
//   - 右の「≡」をドラッグ → ファイル全体のセルを追加
//   - セルを空にすると、そのセル (と対応ノード) を削除

#import <Cocoa/Cocoa.h>
#import <AVFoundation/AVFoundation.h>
#import <objc/message.h>

#include "nx_editor_model.hpp"

#include <algorithm>
#include <cstring>
#include <unistd.h>
#include <string>
#include <vector>

static NSString *const NxLinePasteboardType = @"org.neodax.editor.line";
static NSString *const NxFilePasteboardType = @"org.neodax.editor.file";
static NSString *const NxBackpackPasteboardType = @"org.neodax.editor.backpack";

// バックパックに覚えるSnippetの最大数。古いものから捨てる。
static const NSInteger NxBackpackMax = 60;

static NSColor *NxBg(void)     { return [NSColor colorWithCalibratedRed:0.08 green:0.09 blue:0.11 alpha:1]; }
static NSColor *NxPanel(void)  { return [NSColor colorWithCalibratedRed:0.11 green:0.12 blue:0.15 alpha:1]; }
static NSColor *NxCellBg(void) { return [NSColor colorWithCalibratedRed:0.13 green:0.14 blue:0.18 alpha:1]; }
static NSColor *NxLine(void)   { return [NSColor colorWithCalibratedRed:0.24 green:0.27 blue:0.33 alpha:1]; }
static NSColor *NxText(void)   { return [NSColor colorWithCalibratedRed:0.86 green:0.88 blue:0.92 alpha:1]; }
static NSColor *NxDim(void)    { return [NSColor colorWithCalibratedRed:0.50 green:0.54 blue:0.62 alpha:1]; }
static NSColor *NxAccent(void) { return [NSColor colorWithCalibratedRed:0.36 green:0.62 blue:0.92 alpha:1]; }
static NSColor *NxSelect(void) { return [NSColor colorWithCalibratedRed:0.22 green:0.35 blue:0.52 alpha:1]; }

static NSString *NxTrim(NSString *s) {
    return [s stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
}

static NSInteger NxLineCount(NSString *s) {
    if (s.length == 0) return 1;
    NSInteger n = 1;
    for (NSUInteger i = 0; i < s.length; i++)
        if ([s characterAtIndex:i] == '\n' && i + 1 < s.length) n++;
    return n;
}

static NSInteger NxLineIndex(NSString *s, NSUInteger loc) {
    if (loc > s.length) loc = s.length;
    NSInteger n = 0;
    for (NSUInteger i = 0; i < loc; i++)
        if ([s characterAtIndex:i] == '\n') n++;
    return n;
}

static NSUInteger NxLineStart(NSString *s, NSInteger line) {
    if (line <= 0) return 0;
    NSInteger n = 0;
    for (NSUInteger i = 0; i < s.length; i++) {
        if ([s characterAtIndex:i] == '\n') {
            n++;
            if (n == line) return i + 1;
        }
    }
    return s.length;
}

/* IME の変換中 (marked text) を確定させる。
   Return を 1 回だけ送る。変換前のひらがなではなく、
   変換途中の候補 (漢字) が入るようにするため。 */
static void NxCommitMarkedText(void) {
    CGEventRef down = CGEventCreateKeyboardEvent(NULL, 36, true);
    CGEventRef up   = CGEventCreateKeyboardEvent(NULL, 36, false);
    if (down) { CGEventPost(kCGHIDEventTap, down); CFRelease(down); }
    if (up)   { CGEventPost(kCGHIDEventTap, up);   CFRelease(up); }
}

// 今の 1 番目の応答者が「変換中」かどうか。変換中なら確定させる。
// 入力欄 (NSTextField) は field editor が変換を持つので、そこも見る。
static BOOL NxIsComposing(id fr) {
    if (!fr) return NO;
    if ([fr isKindOfClass:[NSControl class]]) {
        NSTextView *ed = (NSTextView *)[(NSControl *)fr currentEditor];
        if (ed && [ed hasMarkedText]) return YES;
    }
    if ([fr isKindOfClass:[NSTextView class]]) {
        if ([(NSTextView *)fr hasMarkedText]) return YES;
    }
    return NO;
}

static BOOL NxCommitIMEIfComposing(NSWindow *w) {
    if (!w) return NO;
    if (!NxIsComposing(w.firstResponder)) return NO;
    NxCommitMarkedText();
    return YES;
}

static NSInteger NxLineLength(NSString *s, NSInteger line) {
    NSUInteger a = NxLineStart(s, line);
    if (a >= s.length) return 0;
    NSRange r = [s rangeOfString:@"\n" options:0 range:NSMakeRange(a, s.length - a)];
    return r.location == NSNotFound ? (NSInteger)(s.length - a) : (NSInteger)r.location;
}

@class NxEditorController;
@class NxBackpackWindow;
@class NxOverviewWindow;
@class NxBackpackPicker;
@class NxModeStrip;

// ------------------------------------------------------------------
// セル
// ------------------------------------------------------------------
typedef NS_ENUM(NSInteger, NxCellKind) {
    NxCellNode = 0,
    NxCellDerived = 1,
    NxCellOriginal = 2,
};

@interface NxEditorCell : NSObject
@property (nonatomic) NxCellKind kind;
@property (nonatomic, copy) NSString *title;
@property (nonatomic, copy) NSString *subtitle;
@property (nonatomic, copy) NSString *file;
@property (nonatomic) NSInteger startLine;
@property (nonatomic) NSInteger endLine;
@property (nonatomic) NSInteger nodeIndex;
@property (nonatomic, copy) NSString *originalText;
@end
@implementation NxEditorCell
@end

// ------------------------------------------------------------------
// 編集可能なコード
// ------------------------------------------------------------------
@interface NxCodeTextView : NSTextView
@property (nonatomic, weak) NxEditorController *controller;
@property (nonatomic, strong) NxEditorCell *cell;
@property (nonatomic) BOOL semanticNameActive;
- (void)updateSemanticName;
@end

// ------------------------------------------------------------------
// 1 セル分の枠
// ------------------------------------------------------------------
@interface NxCellView : NSView
@property (nonatomic, strong) NxEditorCell *cell;
@property (nonatomic, strong) NSTextView *textView;
- (instancetype)initWithCell:(NxEditorCell *)cell controller:(NxEditorController *)controller;
- (CGFloat)heightForWidth:(CGFloat)width;
- (void)applyCell;
@end

// ------------------------------------------------------------------
// セルを縦に直結するスタック
// ------------------------------------------------------------------
@interface NxCellStackView : NSView <NSDraggingDestination>
@property (nonatomic, weak) NxEditorController *controller;
@property (nonatomic, strong) NSMutableArray<NxCellView *> *cellViews;
- (void)insertCellView:(NxCellView *)v atIndex:(NSInteger)idx;
- (void)removeCellView:(NxCellView *)v;
- (void)relayout;
- (NSInteger)insertionIndexForPoint:(NSPoint)p;
@end

// ------------------------------------------------------------------
// 四角いウィンドウ
// ------------------------------------------------------------------
@interface NxFlippedView : NSView
@end
@implementation NxFlippedView
- (BOOL)isFlipped { return YES; }
@end

// Cocoa の丸い標準コントロール (NSSearchField / NSComboBox / NSButton) は
// 見た目に使わない。四角い自前 View を基本部品にする。
@interface NxBinaryView : NxFlippedView
@property (nonatomic, strong) NSColor *fillColor;
@property (nonatomic, strong) NSColor *borderColor;
@property (nonatomic) BOOL drawsBorder;
@end

@implementation NxBinaryView
- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.fillColor = NxPanel();
    self.borderColor = NxLine();
    self.drawsBorder = YES;
    return self;
}
- (void)drawRect:(NSRect)dirty {
    [(self.fillColor ?: NxPanel()) setFill];
    NSRectFill(self.bounds);
    if (self.drawsBorder) {
        [(self.borderColor ?: NxLine()) setStroke];
        NSBezierPath *p = [NSBezierPath bezierPathWithRect:NSInsetRect(self.bounds, 0.5, 0.5)];
        p.lineWidth = 1;
        [p stroke];
    }
}
@end

@interface NxSquareField : NxBinaryView
@property (nonatomic, strong) NSTextField *field;
- (instancetype)initWithFrame:(NSRect)frame placeholder:(NSString *)placeholder;
- (NSString *)textValue;
- (void)setTextValue:(NSString *)s;
@end

@implementation NxSquareField
- (instancetype)initWithFrame:(NSRect)frame placeholder:(NSString *)placeholder {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.field = [[NSTextField alloc] initWithFrame:NSMakeRect(6, 2, frame.size.width - 12, frame.size.height - 4)];
    self.field.bezeled = NO;
    self.field.bordered = NO;
    self.field.drawsBackground = NO;
    self.field.focusRingType = NSFocusRingTypeNone;
    self.field.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    self.field.textColor = NxText();
    self.field.placeholderString = placeholder;
    self.field.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [self addSubview:self.field];
    return self;
}
- (NSString *)textValue { return self.field.stringValue ?: @""; }
- (void)setTextValue:(NSString *)s { self.field.stringValue = s ?: @""; }
@end

@interface NxSquareButton : NxBinaryView
@property (nonatomic, copy) NSString *title;
@property (nonatomic, weak) id target;
@property (nonatomic) SEL action;
@end

/* 作業用フォルダを決める小さなポップアップ。
   標準のシートは角丸なので使わない。枠は 1px の直線だけ。
   上から: 見出し → パスの入力 → 最近使った候補 → 決定 / 中止。
   Enter で決定、Esc で中止。マウスが要らない。 */
@interface NxWorkFolderPanel : NSPanel <NSTextFieldDelegate>
@property (nonatomic, copy) void (^onDone)(NSString *path);
@property (nonatomic, strong) NxSquareField *pathField;
@property (nonatomic, strong) NSTextField *hint;
@property (nonatomic, strong) NSMutableArray<NSString *> *recent;
@property (nonatomic) NSInteger pick;
- (void)presentInWindow:(NSWindow *)parent defaultPath:(NSString *)path recent:(NSArray<NSString *> *)recent;
@end

@implementation NxSquareButton
- (instancetype)initWithFrame:(NSRect)frame title:(NSString *)title {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.title = title;
    return self;
}
- (void)drawRect:(NSRect)dirty {
    [super drawRect:dirty];
    NSDictionary *a = @{NSForegroundColorAttributeName: NxText(),
                        NSFontAttributeName: [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightSemibold]};
    NSSize sz = [self.title sizeWithAttributes:a];
    [self.title drawAtPoint:NSMakePoint((self.bounds.size.width - sz.width) / 2,
                                        (self.bounds.size.height - sz.height) / 2)
             withAttributes:a];
}
- (void)mouseDown:(NSEvent *)event {
    if (self.target && self.action && [self.target respondsToSelector:self.action])
        [NSApp sendAction:self.action to:self.target from:self];
}
@end
@implementation NxWorkFolderPanel

- (instancetype)init {
    NSRect r = NSMakeRect(0, 0, 560, 232);
    self = [super initWithContentRect:r
                            styleMask:NSWindowStyleMaskBorderless
                              backing:NSBackingStoreBuffered
                                defer:NO];
    if (!self) return nil;
    self.backgroundColor = NxPanel();
    self.opaque = YES;
    self.hasShadow = YES;
    self.level = NSFloatingWindowLevel;
    [self setReleasedWhenClosed:NO];

    NxFlippedView *root = [[NxFlippedView alloc] initWithFrame:r];
    root.wantsLayer = YES;
    root.layer.borderWidth = 1;
    root.layer.borderColor = NxLine().CGColor;
    [self setContentView:root];

    NSTextField *title = [NSTextField labelWithString:@"作業用フォルダ"];
    title.font = [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightSemibold];
    title.textColor = NxText();
    title.frame = NSMakeRect(18, 16, 300, 18);
    [root addSubview:title];

    NSTextField *sub = [NSTextField labelWithString:
        @"ブラウザのチートと取り込んだ HTML は、ここに置く。"];
    sub.font = [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightRegular];
    sub.textColor = NxDim();
    sub.frame = NSMakeRect(18, 38, 500, 14);
    [root addSubview:sub];

    self.pathField = [[NxSquareField alloc] initWithFrame:NSMakeRect(18, 62, 524, 28)
                                             placeholder:@"~/Documents/作業  (Tab で候補 / Enter で決定)"];
    self.pathField.field.delegate = self;
    self.pathField.field.target = self;
    self.pathField.field.action = @selector(commit);
    [root addSubview:self.pathField];

    self.hint = [NSTextField labelWithString:@""];
    self.hint.font = [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightRegular];
    self.hint.textColor = NxAccent();
    self.hint.frame = NSMakeRect(18, 96, 524, 60);
    self.hint.maximumNumberOfLines = 3;
    [root addSubview:self.hint];

    NxSquareButton *ok = [[NxSquareButton alloc] initWithFrame:NSMakeRect(404, 190, 66, 26)
                                                         title:@"決定"];
    ok.target = self;
    ok.action = @selector(commit);
    [root addSubview:ok];

    NxSquareButton *cancel = [[NxSquareButton alloc] initWithFrame:NSMakeRect(476, 190, 66, 26)
                                                             title:@"中止"];
    cancel.target = self;
    cancel.action = @selector(cancel);
    [root addSubview:cancel];

    NSTextField *keys = [NSTextField labelWithString:@"Enter 決定    Esc 中止    Tab 候補"];
    keys.font = [NSFont monospacedSystemFontOfSize:9 weight:NSFontWeightRegular];
    keys.textColor = NxDim();
    keys.frame = NSMakeRect(18, 194, 360, 14);
    [root addSubview:keys];
    return self;
}

- (BOOL)canBecomeKeyWindow { return YES; }

- (void)presentInWindow:(NSWindow *)parent defaultPath:(NSString *)path recent:(NSArray<NSString *> *)recent {
    self.recent = [recent mutableCopy] ?: [NSMutableArray array];
    self.pick = 0;
    self.pathField.textValue = path ?: [self suggestedPath];
    [self refreshHint];
    NSRect pf = parent.frame;
    NSRect r = self.frame;
    r.origin.x = NSMidX(pf) - NSWidth(r) / 2;
    r.origin.y = NSMidY(pf) - NSHeight(r) / 2;
    [self setFrame:r display:YES];
    [parent addChildWindow:self ordered:NSWindowAbove];
    [self makeKeyAndOrderFront:nil];
    [self makeFirstResponder:self.pathField.field];
    [self.pathField.field selectText:nil];
}

- (NSString *)suggestedPath {
    NSString *home = NSHomeDirectory();
    return [home stringByAppendingPathComponent:@"Documents/作業用"];
}

- (void)refreshHint {
    NSMutableString *m = [NSMutableString string];
    [m appendFormat:@"候補 %ld 件", (long)self.recent.count];
    if (self.recent.count) {
        NSInteger i = self.pick % (NSInteger)self.recent.count;
        [m appendFormat:@"   現在: %@", self.recent[(NSUInteger)i]];
    }
    NSString *p = self.pathField.textValue;
    if (p.length) {
        BOOL dir = NO;
        BOOL exists = [[NSFileManager defaultManager] fileExistsAtPath:p isDirectory:&dir];
        [m appendFormat:@"\n%@ %@", exists && dir ? @"既存" : @"新規作成", p];
    }
    self.hint.stringValue = m;
}

- (void)controlTextDidChange:(NSNotification *)n { [self refreshHint]; }

- (BOOL)control:(NSControl *)c textView:(NSTextView *)tv doCommandBySelector:(SEL)sel {
    if (sel == @selector(insertTab:)) {
        if (self.recent.count) {
            self.pick = (self.pick + 1) % (NSInteger)self.recent.count;
            self.pathField.textValue = self.recent[(NSUInteger)self.pick];
            [self refreshHint];
        }
        return YES;
    }
    if (sel == @selector(cancelOperation:)) { [self cancel]; return YES; }
    return NO;
}

- (void)commit {
    NSString *p = [self.pathField.textValue stringByExpandingTildeInPath];
    while (p.length > 1 && [p hasSuffix:@"/"]) p = [p substringToIndex:p.length - 1];
    if (!p.length) { NSBeep(); return; }
    if (self.onDone) self.onDone(p);
    [self close];
}

- (void)cancel {
    [self close];
}

@end


// ------------------------------------------------------------------
// 開いている元ファイルのタブ (キーボードだけで切り替える)
//
// 左のファイル番号欄と重複させない。番号は番号欄が持ち、
// ここは「開いた順の列」と「今どれか」を示す位置表示に絞る。
// ------------------------------------------------------------------
@interface NxTabBar : NxBinaryView
@property (nonatomic, weak) id controller;
@property (nonatomic, strong) NSMutableArray<NSNumber *> *files;   // file id
@property (nonatomic) NSInteger current;                          // files の添字
- (void)openFileId:(NSInteger)fid;
- (void)selectOffset:(NSInteger)delta;
- (void)selectIndex:(NSInteger)i;
@end

@implementation NxTabBar

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.files = [NSMutableArray array];
    self.current = 0;
    return self;
}

- (BOOL)canBecomeKeyView { return YES; }
- (BOOL)acceptsFirstResponder { return YES; }

- (void)openFileId:(NSInteger)fid {
    if (fid <= 0) return;
    for (NSInteger i = 0; i < (NSInteger)self.files.count; i++) {
        if (self.files[(NSUInteger)i].integerValue == fid) {
            [self selectIndex:i];
            return;
        }
    }
    [self.files addObject:@(fid)];
    [self selectIndex:(NSInteger)self.files.count - 1];
}

- (void)selectOffset:(NSInteger)delta {
    if (!self.files.count) return;
    NSInteger n = (NSInteger)self.files.count;
    [self selectIndex:((self.current + delta) % n + n) % n];
}

- (void)selectIndex:(NSInteger)i {
    if (i < 0 || i >= (NSInteger)self.files.count) return;
    self.current = i;
    self.needsDisplay = YES;
    [(id)self.controller performSelector:@selector(showFileId:line:)
                                        withObject:@(self.files[(NSUInteger)i].integerValue)
                                        withObject:@(0)];
}

- (NSDictionary *)attrs:(BOOL)selected {
    return @{NSFontAttributeName: [NSFont monospacedSystemFontOfSize:10
                                             weight:selected ? NSFontWeightSemibold : NSFontWeightRegular],
             NSForegroundColorAttributeName: selected ? NxText() : NxDim()};
}

- (void)drawRect:(NSRect)dirty {
    [super drawRect:dirty];
    if (!self.controller) return;
    nxedit::Project *proj = (nxedit::Project *)(__bridge void *)((id (*)(id, SEL))objc_msgSend)(self.controller, @selector(project));
    CGFloat x = 4, h = self.bounds.size.height;
    for (NSInteger i = 0; i < (NSInteger)self.files.count; i++) {
        NSInteger fid = self.files[(NSUInteger)i].integerValue;
        const nxedit::SourceFile *f = proj ? proj->file_by_id((int)fid) : nullptr;
        if (!f) continue;
        // ファイル名だけを出し、同じファイル内の行はラベル側で示す。
        std::string name = f->path;
        size_t sl = name.find_last_of('/');
        if (sl != std::string::npos) name = name.substr(sl + 1);
        BOOL sel = (i == self.current);
        NSString *t = [NSString stringWithFormat:@"%d %s", f->id, name.c_str()];
        NSDictionary *a = [self attrs:sel];
        NSSize sz = [t sizeWithAttributes:a];
        CGFloat w = sz.width + 12;
        NSRect r = NSMakeRect(x, 2, w, h - 4);
        [(sel ? NxSelect() : NxPanel()) setFill];
        NSRectFill(r);
        if (sel) {
            [NxAccent() setFill];
            NSRectFill(NSMakeRect(x, h - 3, w, 2));
        }
        [t drawAtPoint:NSMakePoint(x + 6, (h - sz.height) / 2) withAttributes:a];
        x += w + 2;
    }
    if (!self.files.count) {
        [@"(まだ無し)" drawAtPoint:NSMakePoint(6, (h - 12) / 2) withAttributes:[self attrs:NO]];
    }
}

// クリックしたタブへ切り替える (マウスでも同じ列を使えるようにする)。
- (void)mouseDown:(NSEvent *)event {
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    nxedit::Project *proj = (nxedit::Project *)(__bridge void *)((id (*)(id, SEL))objc_msgSend)(self.controller, @selector(project));
    CGFloat x = 4;
    for (NSInteger i = 0; i < (NSInteger)self.files.count; i++) {
        NSInteger fid = self.files[(NSUInteger)i].integerValue;
        const nxedit::SourceFile *f = proj ? proj->file_by_id((int)fid) : nullptr;
        if (!f) continue;
        std::string name = f->path;
        size_t sl = name.find_last_of('/');
        if (sl != std::string::npos) name = name.substr(sl + 1);
        NSString *t = [NSString stringWithFormat:@"%d %s", f->id, name.c_str()];
        CGFloat w = [t sizeWithAttributes:[self attrs:YES]].width + 12;
        if (p.x >= x && p.x < x + w) { [self selectIndex:i]; return; }
        x += w + 2;
    }
}

@end

@interface NxTitleBar : NxFlippedView
@property (nonatomic, weak) NSWindow *hostWindow;
@property (nonatomic, strong) NSTextField *label;
@end

@interface NxResizeHandle : NSView
@property (nonatomic, weak) NSWindow *hostWindow;
@end

@interface NxFileDragHandle : NSView <NSDraggingSource>
@property (nonatomic, copy) NSString *path;
@end

@interface NxSquareWindow : NSWindow
@property (nonatomic, weak) NxEditorController *controller;
@end

// ==================================================================
// コントローラ
// ==================================================================
@interface NxEditorController : NSObject <NSApplicationDelegate, NSTableViewDataSource,
    NSTableViewDelegate, NSTextFieldDelegate, NSTextViewDelegate> {
    nxedit::Project *_project;
    std::vector<bool> _nodeAlive;
    std::vector<NSInteger> _visibleNodeIndexes;
}
@property (nonatomic, strong) NxSquareWindow *window;
@property (nonatomic, strong) NxTitleBar *titleBar;
@property (nonatomic, strong) NSTableView *nodeTable;
@property (nonatomic, strong) NSTableView *lineTable;
@property (nonatomic, strong) NSScrollView *nodeScroll;
@property (nonatomic, strong) NSScrollView *lineScroll;
@property (nonatomic, strong) NSScrollView *cellScroll;
@property (nonatomic, strong) NxCellStackView *stack;
@property (nonatomic, strong) NxSquareField *searchBox;
@property (nonatomic, strong) NxTabBar *tabBar;
@property (nonatomic, strong) NxSquareField *fileBox;
@property (nonatomic, strong) NxSquareButton *saveButton;
@property (nonatomic, strong) NSTextField *fileLabel;
@property (nonatomic, strong) NSTextField *status;
@property (nonatomic, strong) NxFileDragHandle *fileDrag;
@property (nonatomic, strong) NSMutableArray<NxEditorCell *> *cells;
@property (nonatomic, copy) NSString *rootPath;
@property (nonatomic, copy) NSString *mapPath;
@property (nonatomic, copy) NSString *workPath;   // 作業用フォルダ (ブラウザのチートの置き場)
@property (nonatomic, strong) NxWorkFolderPanel *workPanel;
@property (nonatomic) NSInteger currentFileId;
@property (nonatomic) BOOL loaded;
/* 編集中のどこにいても効く 1 本のコマンド入力。
   ":" で始め、引数は数字。モードは持たない (切替の 1 操作を挟まない)。 */
@property (nonatomic, copy) NSMutableString *cmd;
@property (nonatomic) BOOL cmdOpen;
@property (nonatomic, copy) NSString *lastVerified;
@property (nonatomic, strong) AVAudioPlayer *player;   // 鳴らすための 1 個を使い回す
@property (nonatomic, strong) NSTextField *cmdLabel;

/* ---- バックパック (よく使うコード) ----
   独立フレームに置き、ドラッグで中央セルへ差し込む。
   中身は「文字入力モードでドラッグ選択 → Enter」で覚える。改行は持たない。 */
@property (nonatomic, strong) NSMutableArray<NSString *> *backpack;   // 新しい順
@property (nonatomic, copy) NSString *lastExtracted;                  // 直前に取り出したコード
@property (nonatomic) BOOL backpackMode;                              // クリックで置くモード
@property (nonatomic, strong) NxBackpackWindow *backpackWindow;
@property (nonatomic, strong) NxBackpackPicker *picker;
@property (nonatomic, strong) NxModeStrip *modeStrip;

/* ---- 総覧 (情報・手順のボタン切替) ----
   ノード / 関数 / 手順 (/ コマンド) を 1 枚で総覧する独立フレーム。
   ボタンで対象を切り替え、行のクリックで飛ぶ (手順は差し込む)。 */
@property (nonatomic, strong) NxOverviewWindow *overviewWindow;
@property (nonatomic) NSInteger overviewCategory;   // 0=ノード 1=関数 2=手順
@property (nonatomic, weak) NxCodeTextView *activeCode;
@property (nonatomic) BOOL shiftDown;       // shift を押している間
@property (nonatomic) BOOL shiftUsed;       // shift 和其它のキーを押した (単押しではない)

- (nxedit::Project *)project;
- (void)reloadNodeTable;
- (void)showNodeAtIndex:(NSInteger)idx;
- (void)showFileId:(NSInteger)fid line:(NSInteger)line;
- (void)nextFileTab;
- (void)prevFileTab;
- (void)focusSearchCell;
- (void)focusFileCell;
- (void)verifyCurrent;
- (NSString *)autoAnalyzeFor:(NSString *)example;
- (void)scheduleVerify;
- (NSString *)specForNodeDir:(NSString *)dir;
- (NSString *)lastLine:(NSString *)out prefix:(NSString *)prefix;
- (void)addSemanticCellForTextView:(NxCodeTextView *)tv above:(BOOL)above;
- (void)focusCellFromTextView:(NxCodeTextView *)tv delta:(NSInteger)delta;
- (void)cellTextChanged:(NxCodeTextView *)tv;
- (void)removeCellViewForTextView:(NxCodeTextView *)tv;
- (NSInteger)insertIndexForDrop:(NSPoint)p;
- (void)acceptDropItems:(NSArray<NSPasteboardItem *> *)items atIndex:(NSInteger)idx;
- (void)saveAll;
- (void)commandKey:(NSString *)ch keyCode:(unsigned short)code ctrl:(BOOL)ctrl;
- (void)commandFlush;
- (void)commandClear;
- (void)commandSelectCell:(NSInteger)num;
- (void)commandRun:(NSString *)body;

/* ---- バックパック ---- */
- (void)toggleBackpackMode;
- (void)shiftTap;
- (BOOL)handleShiftEvent:(NSEvent *)event;
- (void)openPicker;
- (void)closePicker;
- (void)pickerSearchDone;      // 検索欄で Return (IME なし) → 一覧へ
- (void)pickerSearchFocus;     // 一覧から検索欄へ戻る
- (void)pickerConfirm;         // 右矢印: 選んだコードを差し込む
- (void)pickerListMoved;
- (void)storeSelectionFromTextView:(NxCodeTextView *)tv;
- (void)insertSnippet:(NSString *)s atIndex:(NSUInteger)i inTextView:(NxCodeTextView *)tv;
- (void)backpackAdd:(NSString *)s;
- (void)backpackReload;
- (void)backpackSave;
- (NSString *)backpackPath;
- (void)updateModeStrip;

/* ---- 総覧と / コマンド ---- */
- (void)toggleOverview;
- (NSArray<NSDictionary *> *)overviewItems;
- (void)overviewSelectRow:(NSInteger)i;
- (BOOL)trySlashInTextView:(NxCodeTextView *)tv;   // YES = その行は / だった
- (void)runRootLine:(NSString *)line;              // root で 1 行実行 (既存のコマンド)
@end

// ==================================================================
// バックパック (よく使うコードの置き場)
//
// 3 つの部品:
//   NxBackpackWindow : 独立フレーム。覚えるコードの一覧。ドラッグで取り出す。
//   NxBackpackPicker : 検索ボックスの下に出るトグル。検索欄 + 履歴一覧。
//   NxModeStrip      : 文字入力 / クリックで置く のモード帯。
// ==================================================================

// ---- 独立フレームの中身 (一覧) ----
@interface NxBackpackView : NxFlippedView <NSDraggingSource>
@property (nonatomic, weak) NxEditorController *controller;
@property (nonatomic) NSInteger selected;
- (void)reloadItems;
@end

// ---- 独立フレーム (バックパック本体) ----
@interface NxBackpackWindow : NSPanel
@property (nonatomic, weak) NxEditorController *controller;
@property (nonatomic, strong) NxBackpackView *view;
- (void)reloadItems;
@end

// ---- トグルの検索欄 ----
@interface NxPickerField : NSTextField
@property (nonatomic, weak) NxEditorController *controller;
@end

// ---- トグルの一覧 (上下で選び、右で確定) ----
@interface NxPickerListView : NSView
@property (nonatomic, weak) NxEditorController *controller;
@property (nonatomic, strong) NSMutableArray<NSString *> *items;
@property (nonatomic) NSInteger selected;
- (void)reloadItems;
- (void)moveBy:(NSInteger)delta;
- (NSString *)selectedText;
@end

// ---- 検索ボックスの下に出るトグル ----
@interface NxBackpackPicker : NxBinaryView
@property (nonatomic, weak) NxEditorController *controller;
@property (nonatomic, strong) NxPickerField *field;
@property (nonatomic, strong) NxPickerListView *list;
- (void)showPicker;
- (void)hidePicker;
@end

// ---- モード帯 ----
@interface NxModeStrip : NxBinaryView
@property (nonatomic, weak) NxEditorController *controller;
@end

@implementation NxBackpackView

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.selected = 0;
    return self;
}

- (void)reloadItems { self.needsDisplay = YES; }

- (NSString *)textAtRow:(NSInteger)i {
    NSArray *items = self.controller.backpack;
    if (i < 0 || i >= (NSInteger)items.count) return nil;
    return items[(NSUInteger)i];
}

- (NSInteger)rowAtPoint:(NSPoint)p {
    NSArray *items = self.controller.backpack;
    if (p.y < 18) return -1;
    NSInteger i = (NSInteger)((p.y - 18) / 16);
    if (i < 0 || i >= (NSInteger)items.count) return -1;
    return i;
}

- (void)drawRect:(NSRect)dirty {
    [NxBg() setFill];
    NSRectFill(self.bounds);

    // 見出し。ドラッグで窓を動かすところ。
    [NxAccent() setFill];
    NSRectFill(NSMakeRect(0, 0, self.bounds.size.width, 16));
    [@" backpack " drawAtPoint:NSMakePoint(6, 2) withAttributes:
        @{NSForegroundColorAttributeName: [NSColor colorWithCalibratedWhite:0.05 alpha:1],
          NSFontAttributeName: [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightSemibold]}];

    NSArray *items = self.controller.backpack;
    NSMutableParagraphStyle *ps = [[NSMutableParagraphStyle alloc] init];
    ps.lineBreakMode = NSLineBreakByTruncatingTail;
    for (NSInteger i = 0; i < (NSInteger)items.count; i++) {
        CGFloat y = 18 + i * 16;
        if (y + 16 > self.bounds.size.height) break;
        BOOL sel = (i == self.selected);
        if (sel) {
            [NxSelect() setFill];
            NSRectFill(NSMakeRect(0, y, self.bounds.size.width, 16));
        }
        NSString *t = [NSString stringWithFormat:@" %ld] %@", (long)(i + 1), items[(NSUInteger)i]];
        [t drawInRect:NSMakeRect(6, y + 1, self.bounds.size.width - 12, 14) withAttributes:
            @{NSForegroundColorAttributeName: sel ? NxText() : NxDim(),
              NSFontAttributeName: [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightRegular],
              NSParagraphStyleAttributeName: ps}];
    }
    if (!items.count) {
        [@"(空)" drawAtPoint:NSMakePoint(6, 22) withAttributes:
            @{NSForegroundColorAttributeName: NxDim(),
              NSFontAttributeName: [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightRegular]}];
    }
}

- (void)mouseDown:(NSEvent *)event {
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    if (p.y < 16) {                       // 見出しは窓を動かす
        [self.window performWindowDragWithEvent:event];
        return;
    }
    NSInteger i = [self rowAtPoint:p];
    if (i < 0) return;
    self.selected = i;
    self.needsDisplay = YES;
}

- (void)mouseDragged:(NSEvent *)event {
    NSString *s = [self textAtRow:self.selected];
    if (!s.length) return;
    NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
    [item setString:s forType:NxBackpackPasteboardType];
    [item setString:s forType:NSPasteboardTypeString];
    NSDraggingItem *di = [[NSDraggingItem alloc] initWithPasteboardWriter:item];
    di.draggingFrame = NSMakeRect(0, 0, 120, 16);
    [self beginDraggingSessionWithItems:@[di] event:event source:self];
}

- (NSDragOperation)draggingSession:(NSDraggingSession *)session
    sourceOperationMaskForDraggingContext:(NSDraggingContext)context {
    return NSDragOperationCopy;
}

@end

@implementation NxBackpackWindow

- (instancetype)init {
    NSRect r = NSMakeRect(0, 0, 280, 220);
    self = [super initWithContentRect:r
                            styleMask:NSWindowStyleMaskBorderless
                              backing:NSBackingStoreBuffered
                                defer:NO];
    if (!self) return nil;
    self.backgroundColor = NxBg();
    self.opaque = YES;
    self.hasShadow = YES;
    self.level = NSNormalWindowLevel;
    [self setReleasedWhenClosed:NO];
    NxBackpackView *v = [[NxBackpackView alloc] initWithFrame:r];
    [self setContentView:v];
    self.view = v;
    return self;
}

- (void)reloadItems { [self.view reloadItems]; }

- (void)sendEvent:(NSEvent *)event {
    // 独立フレームでも shift 単押しは同じ扱いにする。
    if (self.controller) [self.controller handleShiftEvent:event];
    [super sendEvent:event];
}

@end

@implementation NxPickerField

// 入力欄のキーは field editor が受け取るので、keyDown ではなく
// コントローラの control:textView:doCommandBySelector: で受ける。

@end

@implementation NxPickerListView

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.items = [NSMutableArray array];
    self.selected = 0;
    return self;
}

- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)canBecomeKeyView { return YES; }

- (void)reloadItems {
    [self.items removeAllObjects];
    NSString *q = NxTrim(self.controller.picker.field.stringValue);
    for (NSString *s in self.controller.backpack) {
        if (q.length) {
            NSString *ls = s.lowercaseString;
            if ([ls rangeOfString:q.lowercaseString].location == NSNotFound) continue;
        }
        [self.items addObject:s];
    }
    if (self.selected >= (NSInteger)self.items.count)
        self.selected = (NSInteger)self.items.count - 1;
    if (self.selected < 0) self.selected = 0;
    self.needsDisplay = YES;
}

- (void)moveBy:(NSInteger)delta {
    if (!self.items.count) return;
    NSInteger n = (NSInteger)self.items.count;
    self.selected = ((self.selected + delta) % n + n) % n;
    self.needsDisplay = YES;
    [self.controller pickerListMoved];
}

- (NSString *)selectedText {
    if (self.selected < 0 || self.selected >= (NSInteger)self.items.count) return nil;
    return self.items[(NSUInteger)self.selected];
}

- (void)drawRect:(NSRect)dirty {
    [NxBg() setFill];
    NSRectFill(self.bounds);
    NSMutableParagraphStyle *ps = [[NSMutableParagraphStyle alloc] init];
    ps.lineBreakMode = NSLineBreakByTruncatingTail;
    for (NSInteger i = 0; i < (NSInteger)self.items.count; i++) {
        CGFloat y = i * 16;
        if (y + 16 > self.bounds.size.height) break;
        BOOL sel = (i == self.selected);
        if (sel) {
            [NxSelect() setFill];
            NSRectFill(NSMakeRect(0, y, self.bounds.size.width, 16));
        }
        NSString *t = [NSString stringWithFormat:@" %@", self.items[(NSUInteger)i]];
        [t drawInRect:NSMakeRect(6, y + 1, self.bounds.size.width - 12, 14) withAttributes:
            @{NSForegroundColorAttributeName: sel ? NxText() : NxDim(),
              NSFontAttributeName: [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightRegular],
              NSParagraphStyleAttributeName: ps}];
    }
    if (!self.items.count) {
        [@"(該当なし)" drawAtPoint:NSMakePoint(6, 2) withAttributes:
            @{NSForegroundColorAttributeName: NxDim(),
              NSFontAttributeName: [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightRegular]}];
    }
}

- (void)keyDown:(NSEvent *)event {
    unsigned short key = event.keyCode;
    if (key == 126) { [self moveBy:-1]; return; }   // ↑ : 1 つ前
    if (key == 125) { [self moveBy:1];  return; }   // ↓ : 1 つ後
    if (key == 124) { [self.controller pickerConfirm]; return; }  // → : 確定
    if (key == 36)  { [self.controller pickerConfirm]; return; }  // Return でも確定
    if (key == 53)  { [self.controller pickerSearchFocus]; return; } // Esc : 検索欄へ戻る
    [super keyDown:event];
}

@end

@implementation NxBackpackPicker

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;

    self.field = [[NxPickerField alloc] initWithFrame:NSMakeRect(46, 20, frame.size.width - 54, 18)];
    self.field.bezeled = NO;
    self.field.bordered = NO;
    self.field.drawsBackground = NO;
    self.field.focusRingType = NSFocusRingTypeNone;
    self.field.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    self.field.textColor = NxText();
    self.field.placeholderString = @"検索 (空で全部)";
    [self addSubview:self.field];

    self.list = [[NxPickerListView alloc] initWithFrame:
        NSMakeRect(4, 42, frame.size.width - 8, frame.size.height - 48)];
    [self addSubview:self.list];

    self.hidden = YES;
    return self;
}

- (void)showPicker { self.hidden = NO; self.needsDisplay = YES; }
- (void)hidePicker { self.hidden = YES; }

- (void)drawRect:(NSRect)dirty {
    [super drawRect:dirty];
    [NxAccent() setFill];
    NSRectFill(NSMakeRect(0, 0, self.bounds.size.width, 16));
    [@" backpack: Tab トグル " drawAtPoint:NSMakePoint(6, 2) withAttributes:
        @{NSForegroundColorAttributeName: [NSColor colorWithCalibratedWhite:0.05 alpha:1],
          NSFontAttributeName: [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightSemibold]}];
    [@"検索:" drawAtPoint:NSMakePoint(8, 23) withAttributes:
        @{NSForegroundColorAttributeName: NxDim(),
          NSFontAttributeName: [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightRegular]}];
}

@end

@implementation NxModeStrip

- (void)drawRect:(NSRect)dirty {
    [NxPanel() setFill];
    NSRectFill(self.bounds);
    BOOL click = self.controller.backpackMode;
    NSString *t = click ? @" [CLICK] クリックで置く (shift x1 / Tab=トグル)"
                         : @" [TEXT]  文字入力 (shift x1 で クリックで置くへ)";
    [t drawAtPoint:NSMakePoint(6, 2) withAttributes:
        @{NSForegroundColorAttributeName: click ? NxText() : NxDim(),
          NSFontAttributeName: [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightSemibold]}];
    [NxLine() setFill];
    NSRectFill(NSMakeRect(0, self.bounds.size.height - 1, self.bounds.size.width, 1));
    if (click) {
        [NxAccent() setFill];
        NSRectFill(NSMakeRect(0, 0, 3, self.bounds.size.height - 1));
    }
}

@end

// ==================================================================
// 総覧 (ノード / 関数 / 手順を 1 枚で見る)
//
// 上段のボタンで対象を切り替える (押されている方だけを描く)。
// 行のクリック:
//   ノード / 関数 → その場所を元ファイル欄で開く
//   手順 (/)      → アクティブなセルに差し込む
// データは nx_editor_model が持つもの (nodes / symbols / slash.tsv)。
// 新しい実行器は作らない。
// ==================================================================
@class NxEditorController;
@interface NxOverviewView : NxFlippedView
@property (nonatomic, weak) NxEditorController *controller;
@property (nonatomic) NSInteger selected;
- (void)reloadItems;
- (NSInteger)rowAtPoint:(NSPoint)p;
@end

@interface NxOverviewWindow : NSPanel
@property (nonatomic, weak) NxEditorController *controller;
@property (nonatomic, strong) NxOverviewView *view;
@end

@implementation NxOverviewView

- (NSArray<NSDictionary *> *)items {
    return self.controller ? [self.controller overviewItems] : @[];
}

- (NSInteger)rowAtPoint:(NSPoint)p {
    if (p.y < 40) return -1;
    NSInteger i = (NSInteger)((p.y - 40) / 16);
    return (i >= 0 && i < (NSInteger)self.items.count) ? i : -1;
}

- (void)drawRect:(NSRect)dirty {
    [NxBg() setFill];
    NSRectFill(self.bounds);

    [NxAccent() setFill];
    NSRectFill(NSMakeRect(0, 0, self.bounds.size.width, 16));
    [@" overview " drawAtPoint:NSMakePoint(6, 2) withAttributes:
        @{NSForegroundColorAttributeName: [NSColor colorWithCalibratedWhite:0.05 alpha:1],
          NSFontAttributeName: [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightSemibold]}];

    // ボタン列 (押されている方だけ強調)。トグルはこの 3 つで足りる。
    NSArray<NSString *> *cats = @[@"ノード", @"関数", @"手順"];
    NSInteger cur = self.controller ? self.controller.overviewCategory : 0;
    CGFloat bw = (self.bounds.size.width - 12) / 3.0;
    for (NSInteger i = 0; i < (NSInteger)cats.count; i++) {
        NSRect r = NSMakeRect(6 + i * bw, 18, bw - 4, 16);
        if (i == cur) { [NxSelect() setFill]; NSRectFill(r); }
        [NxLine() setStroke];
        NSFrameRect(r);
        [cats[(NSUInteger)i] drawInRect:r withAttributes:
            @{NSForegroundColorAttributeName: i == cur ? NxText() : NxDim(),
              NSFontAttributeName: [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightSemibold]}];
    }

    NSMutableParagraphStyle *ps = [[NSMutableParagraphStyle alloc] init];
    ps.lineBreakMode = NSLineBreakByTruncatingTail;
    NSArray<NSDictionary *> *items = self.items;
    for (NSInteger i = 0; i < (NSInteger)items.count; i++) {
        CGFloat y = 40 + i * 16;
        if (y + 16 > self.bounds.size.height) break;
        BOOL sel = (i == self.selected);
        if (sel) { [NxSelect() setFill]; NSRectFill(NSMakeRect(0, y, self.bounds.size.width, 16)); }
        NSString *t = items[(NSUInteger)i][@"title"];
        [t drawInRect:NSMakeRect(6, y + 1, self.bounds.size.width - 12, 14) withAttributes:
            @{NSForegroundColorAttributeName: sel ? NxText() : NxDim(),
              NSFontAttributeName: [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightRegular],
              NSParagraphStyleAttributeName: ps}];
    }
    if (!items.count) {
        [@"(空)" drawAtPoint:NSMakePoint(6, 44) withAttributes:
            @{NSForegroundColorAttributeName: NxDim(),
              NSFontAttributeName: [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightRegular]}];
    }
}

- (void)mouseDown:(NSEvent *)event {
    NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
    if (p.y < 16) { [self.window performWindowDragWithEvent:event]; return; }
    if (p.y >= 18 && p.y < 34) {                       // ボタン列 = 対象の切替
        CGFloat bw = (self.bounds.size.width - 12) / 3.0;
        NSInteger i = (NSInteger)((p.x - 6) / bw);
        if (i < 0) i = 0;
        if (i > 2) i = 2;
        if (self.controller) {
            self.controller.overviewCategory = i;
            self.selected = 0;
            self.needsDisplay = YES;
        }
        return;
    }
    NSInteger i = [self rowAtPoint:p];
    if (i < 0) return;
    self.selected = i;
    self.needsDisplay = YES;
    [self.controller overviewSelectRow:i];
}

@end

@implementation NxOverviewWindow

- (instancetype)init {
    NSRect r = NSMakeRect(0, 0, 320, 360);
    self = [super initWithContentRect:r
                            styleMask:NSWindowStyleMaskBorderless
                              backing:NSBackingStoreBuffered
                                defer:NO];
    if (!self) return nil;
    self.backgroundColor = NxBg();
    self.opaque = YES;
    self.hasShadow = YES;
    [self setReleasedWhenClosed:NO];
    NxOverviewView *v = [[NxOverviewView alloc] initWithFrame:r];
    [self setContentView:v];
    self.view = v;
    return self;
}

- (BOOL)canBecomeKeyView { return NO; }
- (BOOL)acceptsFirstResponder { return NO; }

@end

// ==================================================================
// NxCodeTextView
// ==================================================================
@implementation NxCodeTextView

- (void)keyDown:(NSEvent *)event {
    NSEventModifierFlags flags =
        event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
    BOOL ctrl = (flags & NSEventModifierFlagControl) != 0;
    BOOL cmd = (flags & NSEventModifierFlagCommand) != 0;
    unsigned short key = event.keyCode;

    if (cmd && [[event.charactersIgnoringModifiers lowercaseString] isEqualToString:@"s"]) {
        [self.controller saveAll];
        return;
    }

    // タブ切り替えはセル内にカーソルを置いたまま、Ctrl だけで完結させる。
    if (ctrl && key == 48) { // Ctrl+Tab
        if (flags & NSEventModifierFlagShift) [self.controller prevFileTab];
        else [self.controller nextFileTab];
        return;
    }
    if (ctrl && key >= 18 && key <= 26) { // Ctrl+1..9 (18=1, 26=9)
        [self.controller.tabBar selectIndex:(NSInteger)key - 18];
        return;
    }

    // ---- よく使う操作をキーボードだけで (マウス不要) ----
    // セル移動は ⌥↑/⌥↓ (行頭でなくてもセルをまたぐ)。
    // ↑/↓ はテキスト内の移動に残すので、行の端に居るときだけ受け取る。
    if (flags & NSEventModifierFlagOption) {
        if (key == 126) { [self.controller focusCellFromTextView:self delta:-1]; return; }
        if (key == 125) { [self.controller focusCellFromTextView:self delta:1];  return; }
    }

    // ---- バックパック ----
    // Tab (shift モードだけ): 検索ボックスの下に出るトグルを開く。
    if (key == 48 && !ctrl && !cmd) {   // 48 = Tab
        if (self.controller.backpackMode) { [self.controller openPicker]; return; }
    }
    // Enter: 選択があればバックパックに覚える。改行は持たない。
    // 変換中 (marked text) なら IME に任せる。握り潰すと
    // 変換前のひらがなが入ってしまうので、ここでは触らない。
    if (key == 36 && !ctrl && !cmd) {
        if ([self hasMarkedText]) { [super keyDown:event]; return; }
        // coding 中の / コマンド: その行が「/」で始まっていたら展開・実行する
        if (self.selectedRange.length == 0 &&
            [self.controller trySlashInTextView:self]) return;
        if (!self.controller.backpackMode && self.selectedRange.length > 0) {
            [self.controller storeSelectionFromTextView:self];
            return;
        }
    }
    // ノード一覧の絞り込みへ (⌥F) / ファイル番号欄へ (⌥N)
    if (ctrl && key == 3) { [self.controller focusSearchCell]; return; }   // Ctrl+F
    if (ctrl && key == 45) { [self.controller focusFileCell]; return; }    // Ctrl+N
    if (ctrl && key == 31) { [self.controller toggleOverview]; return; }   // Ctrl+O 総覧
    // 保存は ⌘S のほか Ctrl+S でも (Ctrl 系で完結させたいとき用)
    if (ctrl && key == 1) { [self.controller saveAll]; return; }           // Ctrl+S
    // 元ファイルへ (Ctrl+Enter) / 手順の検証 (Ctrl+R)
    // セル内の行の先頭/末尾 (⌘↑/⌘↓ は既に文書端なのでそのまま)

    if (ctrl && key == 36) { // Ctrl+Enter
        NSUInteger loc = self.selectedRange.location;
        NSInteger lineInCell = NxLineIndex(self.string, loc);
        NSInteger fileLine = self.cell.startLine + lineInCell;
        if (self.cell.file.length) {
            int fid = self.controller.project->file_id(self.cell.file.UTF8String);
            if (fid > 0) [self.controller showFileId:fid line:fileLine];
        }
        return;
    }

    if (key == 53) { // Esc
        if (self.cell.kind != NxCellNode) {
            [self.controller removeCellViewForTextView:self];
            return;
        }
    }

    if (key == 123 || key == 124) { // left / right
        [super keyDown:event];
        [self updateSemanticName];
        return;
    }

    if (key == 126 || key == 125) { // up / down
        if (self.semanticNameActive) {
            [self.controller addSemanticCellForTextView:self above:(key == 126)];
            return;
        }
        NSRange sel = self.selectedRange;
        NSInteger line = NxLineIndex(self.string, sel.location);
        NSInteger last = NxLineCount(self.string) - 1;
        if (key == 126 && line == 0) {
            [self.controller focusCellFromTextView:self delta:-1];
            return;
        }
        if (key == 125 && line >= last) {
            [self.controller focusCellFromTextView:self delta:1];
            return;
        }
    }

    [super keyDown:event];
}

- (BOOL)becomeFirstResponder {
    if (self.controller) self.controller.activeCode = self;
    return [super becomeFirstResponder];
}

/* クリックした文字の位置 (文字 indexes)。挿入位置の判定に使う。
   characterIndexForInsertionAtPoint: は「その位置の文字に対応する
   挿入点」を返すので、クリックした文字のところにそのまま入る。 */
- (NSUInteger)characterIndexAtPoint:(NSPoint)p {
    NSUInteger idx = [self characterIndexForInsertionAtPoint:p];
    if (idx > self.string.length) idx = self.string.length;
    return idx;
}

/* 「クリックで置く」モード: クリックした文字の位置に直前のコードを 1 クリックで入れる。
   毎回入れるので、6 クリックすれば 6 箇所が直る。 */
- (void)mouseDown:(NSEvent *)event {
    NxEditorController *ctl = self.controller;
    if (ctl && ctl.backpackMode && ctl.lastExtracted.length) {
        NSPoint p = [self convertPoint:event.locationInWindow fromView:nil];
        NSUInteger idx = [self characterIndexAtPoint:p];
        [ctl insertSnippet:ctl.lastExtracted atIndex:idx inTextView:self];
        [self.window makeFirstResponder:self];
        return;
    }
    [super mouseDown:event];
}

/* バックパックからドラッグでドロップ: ドロップした文字の位置に入れる。 */
- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    if ([sender.draggingPasteboard stringForType:NxBackpackPasteboardType])
        return NSDragOperationCopy;
    return [super draggingEntered:sender];
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    NSString *s = [sender.draggingPasteboard stringForType:NxBackpackPasteboardType];
    if (!s.length) return [super performDragOperation:sender];
    NSPoint p = [self convertPoint:sender.draggingLocation fromView:nil];
    NSUInteger idx = [self characterIndexAtPoint:p];
    [self.controller insertSnippet:s atIndex:idx inTextView:self];
    self.controller.lastExtracted = s;
    self.controller.status.stringValue = [NSString stringWithFormat:@"差し込み: %@", s];
    return YES;
}

- (void)updateSemanticName {
    if (!self.cell || !self.controller) { self.semanticNameActive = NO; return; }
    NSUInteger loc = self.selectedRange.location;
    NSInteger lineInCell = NxLineIndex(self.string, loc);
    NSInteger col = (NSInteger)(loc - NxLineStart(self.string, lineInCell)) + 1;
    NSInteger line = self.cell.startLine + lineInCell;
    const nxedit::Symbol *s = self.controller.project->symbol_for_position(
        self.cell.file.UTF8String, (int)line, (int)col);
    self.semanticNameActive = (s != nullptr);
}

@end

// ==================================================================
// NxCellView
// ==================================================================
@implementation NxCellView

- (instancetype)initWithCell:(NxEditorCell *)cell controller:(NxEditorController *)controller {
    self = [super initWithFrame:NSMakeRect(0, 0, 600, 100)];
    if (!self) return nil;
    self.cell = cell;

    NSTextField *head = [NSTextField labelWithString:cell.title ?: @""];
    head.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightSemibold];
    head.textColor = NxText();
    head.lineBreakMode = NSLineBreakByTruncatingTail;
    head.frame = NSMakeRect(10, 4, 600 - 20, 14);
    head.autoresizingMask = NSViewWidthSizable;
    head.tag = 101;
    [self addSubview:head];

    NSTextField *sub = [NSTextField labelWithString:cell.subtitle ?: @""];
    sub.font = [NSFont monospacedSystemFontOfSize:9 weight:NSFontWeightRegular];
    sub.textColor = NxDim();
    sub.lineBreakMode = NSLineBreakByTruncatingTail;
    sub.frame = NSMakeRect(10, 18, 600 - 20, 12);
    sub.autoresizingMask = NSViewWidthSizable;
    sub.tag = 102;
    [self addSubview:sub];

    NxCodeTextView *tv = [[NxCodeTextView alloc] initWithFrame:NSMakeRect(8, 34, 584, 60)];
    tv.controller = controller;
    tv.cell = cell;
    tv.delegate = controller;
    tv.string = cell.originalText ?: @"";
    tv.font = [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightRegular];
    tv.textColor = NxText();
    tv.backgroundColor = NxCellBg();
    tv.insertionPointColor = NxAccent();
    tv.richText = NO;
    tv.automaticQuoteSubstitutionEnabled = NO;
    tv.automaticDashSubstitutionEnabled = NO;
    tv.automaticTextReplacementEnabled = NO;
    tv.automaticSpellingCorrectionEnabled = NO;
    tv.continuousSpellCheckingEnabled = NO;
    tv.grammarCheckingEnabled = NO;
    tv.verticallyResizable = YES;
    tv.horizontallyResizable = YES;
    tv.minSize = NSMakeSize(0, 0);
    tv.maxSize = NSMakeSize(CGFLOAT_MAX, CGFLOAT_MAX);
    tv.textContainer.widthTracksTextView = NO;
    tv.textContainer.containerSize = NSMakeSize(CGFLOAT_MAX, CGFLOAT_MAX);
    tv.textContainerInset = NSMakeSize(4, 2);
    // バックパックからのドロップを受け取る (文字の位置に入れる)。
    [tv registerForDraggedTypes:@[NxBackpackPasteboardType]];
    [self addSubview:tv];
    self.textView = tv;
    return self;
}

- (void)applyCell {
    NSTextField *head = [self viewWithTag:101];
    NSTextField *sub = [self viewWithTag:102];
    head.stringValue = self.cell.title ?: @"";
    sub.stringValue = self.cell.subtitle ?: @"";
    self.needsDisplay = YES;
}

- (CGFloat)heightForWidth:(CGFloat)width {
    NSInteger lines = NxLineCount(self.textView.string);
    CGFloat lh = 16.0;
    CGFloat h = 34 + std::max<NSInteger>(3, lines) * lh + 8;
    return h;
}

- (void)layout {
    [super layout];
    CGFloat w = self.bounds.size.width;
    NSTextField *head = [self viewWithTag:101];
    NSTextField *sub = [self viewWithTag:102];
    head.frame = NSMakeRect(10, 4, w - 20, 14);
    sub.frame = NSMakeRect(10, 18, w - 20, 12);
    CGFloat th = self.bounds.size.height - 34 - 6;
    self.textView.frame = NSMakeRect(8, 34, std::max<CGFloat>(20, w - 16), std::max<CGFloat>(20, th));
}

- (void)drawRect:(NSRect)dirty {
    [NxPanel() setFill];
    NSRectFill(self.bounds);

    NSColor *accent = self.cell.kind == NxCellNode ? NxAccent()
                    : self.cell.kind == NxCellDerived ? [NSColor colorWithCalibratedRed:0.40 green:0.70 blue:0.95 alpha:1]
                    : [NSColor colorWithCalibratedRed:0.45 green:0.75 blue:0.55 alpha:1];
    [accent setFill];
    NSRectFill(NSMakeRect(0, 0, 3, self.bounds.size.height));

    [NxLine() setStroke];
    NSBezierPath *p = [NSBezierPath bezierPathWithRect:NSInsetRect(self.bounds, 0.5, 0.5)];
    p.lineWidth = 1.0;
    [p stroke];
}

@end

// ==================================================================
// NxCellStackView
// ==================================================================
@implementation NxCellStackView

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.cellViews = [NSMutableArray array];
    [self registerForDraggedTypes:@[NxLinePasteboardType, NxFilePasteboardType]];
    return self;
}

- (BOOL)isFlipped { return YES; }

- (void)insertCellView:(NxCellView *)v atIndex:(NSInteger)idx {
    if (idx < 0 || idx > (NSInteger)self.cellViews.count) idx = (NSInteger)self.cellViews.count;
    [self.cellViews insertObject:v atIndex:(NSUInteger)idx];
    [self addSubview:v];
    [self relayout];
}

- (void)removeCellView:(NxCellView *)v {
    [v removeFromSuperview];
    [self.cellViews removeObject:v];
    [self relayout];
}

- (void)relayout {
    CGFloat w = self.bounds.size.width;
    CGFloat y = 0;
    for (NxCellView *v in self.cellViews) {
        CGFloat h = [v heightForWidth:w];
        v.frame = NSMakeRect(0, y, w, h);
        [v layout];
        y += h;
    }
    CGFloat oldH = self.frame.size.height;
    if (std::abs(oldH - y) > 0.5 || self.frame.size.width != w) {
        self.frame = NSMakeRect(0, 0, w, std::max<CGFloat>(y, 1));
        [self.superview setNeedsLayout:YES];
    }
    self.needsDisplay = YES;
}

- (void)drawRect:(NSRect)dirty {
    [NxBg() setFill];
    NSRectFill(self.bounds);
}

- (NSInteger)insertionIndexForPoint:(NSPoint)p {
    for (NSInteger i = 0; i < (NSInteger)self.cellViews.count; i++) {
        NxCellView *v = self.cellViews[(NSUInteger)i];
        if (p.y < NSMidY(v.frame)) return i;
    }
    return (NSInteger)self.cellViews.count;
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    return NSDragOperationCopy;
}

- (NSDragOperation)draggingUpdated:(id<NSDraggingInfo>)sender {
    return NSDragOperationCopy;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    NSPoint p = [self convertPoint:sender.draggingLocation fromView:nil];
    NSInteger idx = [self insertionIndexForPoint:p];
    [self.controller acceptDropItems:sender.draggingPasteboard.pasteboardItems atIndex:idx];
    return YES;
}

@end

// ==================================================================
// 四角いウィンドウ部品
// ==================================================================
@interface NxSquareRowView : NSTableRowView
@end
@implementation NxSquareRowView
- (void)drawSelectionInRect:(NSRect)dirty {
    if (!self.selected) return;
    // 選択は沈んだ青。文字は白のままなので、選択中も本文が読める。
    [NxSelect() setFill];
    NSRectFill(self.bounds);
    [NxAccent() setFill];
    NSRectFill(NSMakeRect(0, 0, 2, self.bounds.size.height));
}

- (NSColor *)selectionHighlightColor {
    return NxSelect();
}

- (NSTextField *)textForRow:(NSInteger)row {
    return self.subviews.count ? (NSTextField *)self.subviews[0] : nil;
}
- (void)drawBackgroundInRect:(NSRect)dirty {
    [NxPanel() setFill];
    NSRectFill(self.bounds);
}
@end

@implementation NxTitleBar

- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    if (!self) return nil;
    self.label = [NSTextField labelWithString:@"neodax editor — necessary nodes only"];
    self.label.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightSemibold];
    self.label.textColor = NxText();
    self.label.frame = NSMakeRect(10, 8, frame.size.width - 120, 16);
    self.label.autoresizingMask = NSViewWidthSizable;
    [self addSubview:self.label];

    NxSquareButton *close = [[NxSquareButton alloc] initWithFrame:NSMakeRect(frame.size.width - 82, 4, 24, 22) title:@"×"];
    close.target = self;
    close.action = @selector(closeWindow:);
    close.autoresizingMask = NSViewMinXMargin;
    [self addSubview:close];

    NxSquareButton *mini = [[NxSquareButton alloc] initWithFrame:NSMakeRect(frame.size.width - 56, 4, 24, 22) title:@"−"];
    mini.target = self;
    mini.action = @selector(miniWindow:);
    mini.autoresizingMask = NSViewMinXMargin;
    [self addSubview:mini];

    NxSquareButton *zoom = [[NxSquareButton alloc] initWithFrame:NSMakeRect(frame.size.width - 30, 4, 24, 22) title:@"+"];
    zoom.target = self;
    zoom.action = @selector(zoomWindow:);
    zoom.autoresizingMask = NSViewMinXMargin;
    [self addSubview:zoom];
    return self;
}

- (void)drawRect:(NSRect)dirty {
    [NxPanel() setFill];
    NSRectFill(self.bounds);
    [NxLine() setFill];
    NSRectFill(NSMakeRect(0, self.bounds.size.height - 1, self.bounds.size.width, 1));
}

- (void)mouseDown:(NSEvent *)event {
    [self.hostWindow performWindowDragWithEvent:event];
}
- (void)closeWindow:(id)s { [self.hostWindow close]; }
- (void)miniWindow:(id)s { [self.hostWindow miniaturize:nil]; }
- (void)zoomWindow:(id)s { [self.hostWindow zoom:nil]; }

@end

@implementation NxResizeHandle

- (void)drawRect:(NSRect)dirty {
    [NxLine() setStroke];
    NSBezierPath *p = [NSBezierPath bezierPath];
    [p moveToPoint:NSMakePoint(2, 2)];
    [p lineToPoint:NSMakePoint(2, 10)];
    [p moveToPoint:NSMakePoint(6, 2)];
    [p lineToPoint:NSMakePoint(6, 6)];
    p.lineWidth = 1;
    [p stroke];
}

- (void)mouseDown:(NSEvent *)event {
    NSPoint start = [NSEvent mouseLocation];
    NSRect f = self.hostWindow.frame;
    while (YES) {
        NSEvent *e = [self.hostWindow nextEventMatchingMask:NSEventMaskLeftMouseDragged |
                                                        NSEventMaskLeftMouseUp];
        if (!e || e.type == NSEventTypeLeftMouseUp) break;
        NSPoint p = [NSEvent mouseLocation];
        CGFloat dx = p.x - start.x;
        CGFloat dy = p.y - start.y;
        NSRect nf = f;
        nf.size.width = std::max<CGFloat>(820, f.size.width + dx);
        nf.size.height = std::max<CGFloat>(520, f.size.height - dy);
        nf.origin.y = f.origin.y + (f.size.height - nf.size.height);
        [self.hostWindow setFrame:nf display:YES];
    }
}

@end

@implementation NxFileDragHandle

- (void)drawRect:(NSRect)dirty {
    [NxPanel() setFill];
    NSRectFill(self.bounds);
    [NxLine() setStroke];
    [[NSBezierPath bezierPathWithRect:NSInsetRect(self.bounds, 0.5, 0.5)] stroke];
    NSDictionary *a = @{NSForegroundColorAttributeName: NxText(),
                        NSFontAttributeName: [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightBold]};
    [@"≡" drawAtPoint:NSMakePoint(6, 3) withAttributes:a];
}

- (void)mouseDragged:(NSEvent *)event {
    if (!self.path.length) return;
    NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
    [item setString:self.path forType:NxFilePasteboardType];
    NSDraggingItem *di = [[NSDraggingItem alloc] initWithPasteboardWriter:item];
    di.draggingFrame = NSMakeRect(0, 0, 40, 24);
    [self beginDraggingSessionWithItems:@[di] event:event source:self];
}

- (NSDragOperation)draggingSession:(NSDraggingSession *)session
    sourceOperationMaskForDraggingContext:(NSDraggingContext)context {
    return NSDragOperationCopy;
}

@end

@implementation NxSquareWindow

// どのビューがファーストレスポンダでも、":" から始まる入力はここで受ける。
// テキスト編集中でも動くので、モードを先に切り替える操作が要らない。
- (void)sendEvent:(NSEvent *)event {
    if (self.controller) {
        // shift 単押しの判定。モード切替と IME 確定がここに乗る。
        [self.controller handleShiftEvent:event];

        if (event.type == NSEventTypeKeyDown) {
            NSEventModifierFlags f =
                event.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
            BOOL cmdKey = (f & NSEventModifierFlagCommand) != 0;
            BOOL ctrl = (f & NSEventModifierFlagControl) != 0;
            NSString *ch = event.charactersIgnoringModifiers ?: @"";

            // shift と其它のキーを押した → 単押しではない。
            if ((f & NSEventModifierFlagShift) && event.keyCode != 56)
                self.controller.shiftUsed = YES;

            // コマンドが開いている間は、全てのキーをここに集める (エディタに漏らさない)
            if (self.controller.cmdOpen && !cmdKey) {
                [self.controller commandKey:ch keyCode:event.keyCode ctrl:ctrl];
                return;
            }
            // 開いていない状態で ":" (Shift+;) が来たら開始。他は普段どおり通す。
            if (!cmdKey && [ch isEqualToString:@":"]) {
                [self.controller commandKey:ch keyCode:event.keyCode ctrl:ctrl];
                return;
            }
            // Ctrl+Tab / Ctrl+1..9 は、どのビューにフォーカスがあっても窓で受ける。
            if (ctrl && event.keyCode == 48) {
                if (f & NSEventModifierFlagShift) [self.controller prevFileTab];
                else [self.controller nextFileTab];
                return;
            }
            if (ctrl && event.keyCode >= 18 && event.keyCode <= 26) {
                [self.controller.tabBar selectIndex:(NSInteger)event.keyCode - 18];
                return;
            }
        }
    }
    [super sendEvent:event];
}

- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }


@end

// ==================================================================
// Controller 本体
// ==================================================================
@implementation NxEditorController

- (nxedit::Project *)project { return _project; }

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    [self buildWindow];
    if (self.rootPath.length) {
        [self loadProject];
    } else {
        [self openFolderAction:nil];
    }
    [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)a { return YES; }



- (void)buildWindow {
    NSRect frame = NSMakeRect(80, 80, 1280, 820);
    self.window = [[NxSquareWindow alloc]
        initWithContentRect:frame
                  styleMask:(NSWindowStyleMaskBorderless | NSWindowStyleMaskResizable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.window.backgroundColor = NxBg();
    self.window.hasShadow = YES;
    self.window.controller = self;
    [self.window center];

    NxFlippedView *root = [[NxFlippedView alloc] initWithFrame:frame];
    root.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.window.contentView = root;

    self.titleBar = [[NxTitleBar alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, 30)];
    self.titleBar.hostWindow = self.window;
    self.titleBar.autoresizingMask = NSViewWidthSizable;
    [root addSubview:self.titleBar];

    NxResizeHandle *rh = [[NxResizeHandle alloc] initWithFrame:
        NSMakeRect(frame.size.width - 16, frame.size.height - 16, 16, 16)];
    rh.hostWindow = self.window;
    rh.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    [root addSubview:rh];

    CGFloat top = 30;
    CGFloat H = frame.size.height - top;
    CGFloat leftW = 292, rightW = 390;
    CGFloat centerW = frame.size.width - leftW - rightW - 2;

    NxFlippedView *left = [[NxFlippedView alloc] initWithFrame:NSMakeRect(0, top, leftW, H)];
    left.autoresizingMask = NSViewHeightSizable;
    [root addSubview:left];

    NxFlippedView *center = [[NxFlippedView alloc] initWithFrame:
        NSMakeRect(leftW + 1, top, centerW, H)];
    center.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [root addSubview:center];

    NxFlippedView *right = [[NxFlippedView alloc] initWithFrame:
        NSMakeRect(frame.size.width - rightW, top, rightW, H)];
    right.autoresizingMask = NSViewMinXMargin | NSViewHeightSizable;
    [root addSubview:right];

    for (CGFloat x : {leftW, frame.size.width - rightW - 1}) {
        NxFlippedView *sep = [[NxFlippedView alloc] initWithFrame:NSMakeRect(x, top, 1, H)];
        sep.autoresizingMask = NSViewHeightSizable | ((x < 400) ? NSViewMaxXMargin : NSViewMinXMargin);
        sep.wantsLayer = YES;
        sep.layer.backgroundColor = NxLine().CGColor;
        [root addSubview:sep];
    }

    // ---- 左 ----
    self.searchBox = [[NxSquareField alloc] initWithFrame:NSMakeRect(10, 8, leftW - 20, 26)
                                               placeholder:@"検索セル (key / 関数 / ファイル)"];
    self.searchBox.field.delegate = self;
    self.searchBox.field.target = self;
    self.searchBox.field.action = @selector(searchChanged:);
    [left addSubview:self.searchBox];

    self.nodeTable = [[NSTableView alloc] initWithFrame:NSMakeRect(0, 0, leftW - 20, H - 160)];
    self.nodeTable.dataSource = self;
    self.nodeTable.delegate = self;
    self.nodeTable.rowHeight = 46;
    self.nodeTable.headerView = nil;
    NSTableColumn *nc = [[NSTableColumn alloc] initWithIdentifier:@"node"];
    nc.width = leftW - 20;
    [self.nodeTable addTableColumn:nc];
    self.nodeScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(10, 40, leftW - 20, H - 160)];
    self.nodeScroll.hasVerticalScroller = NO;
    self.nodeScroll.hasHorizontalScroller = NO;
    self.nodeScroll.autohidesScrollers = YES;
    self.nodeScroll.documentView = self.nodeTable;
    self.nodeScroll.autoresizingMask = NSViewHeightSizable;
    self.nodeScroll.wantsLayer = YES;
    self.nodeScroll.layer.borderWidth = 1;
    self.nodeScroll.layer.borderColor = NxLine().CGColor;
    [left addSubview:self.nodeScroll];

    // 検索ボックスの下に出るトグル (shift モードのときだけ Tab で開く)。
    self.picker = [[NxBackpackPicker alloc] initWithFrame:NSMakeRect(10, 40, leftW - 20, 190)];
    self.picker.controller = self;
    self.picker.field.controller = self;
    self.picker.field.delegate = self;
    self.picker.list.controller = self;
    [left addSubview:self.picker];

    self.saveButton = [[NxSquareButton alloc] initWithFrame:NSMakeRect(10, H - 104, leftW - 20, 24)
                                                        title:@"保存 (Cmd+S)"];
    self.saveButton.target = self;
    self.saveButton.action = @selector(saveClicked:);
    [left addSubview:self.saveButton];

    self.fileBox = [[NxSquareField alloc] initWithFrame:NSMakeRect(10, H - 72, leftW - 20, 24)
                                             placeholder:@"ファイル番号で開く (例: 3)"];
    self.fileBox.field.delegate = self;
    self.fileBox.field.target = self;
    self.fileBox.field.action = @selector(fileBoxChanged:);
    [left addSubview:self.fileBox];
    self.status = [NSTextField labelWithString:@"読み込み中..."];
    // その場コマンドの表示。普段は短いヒントだけ出し、":" を押すと入力中の文字になる。
    self.cmdLabel = [NSTextField labelWithString:@""];
    self.cmdLabel.font = [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightMedium];
    self.cmdLabel.textColor = NxAccent();
    self.cmdLabel.lineBreakMode = NSLineBreakByTruncatingTail;
    self.cmdLabel.frame = NSMakeRect(10, H - 126, leftW - 20, 18);
    self.cmdLabel.autoresizingMask = NSViewMaxYMargin;
    [left addSubview:self.cmdLabel];
    [self commandShow];
    self.status.font = [NSFont monospacedSystemFontOfSize:9 weight:NSFontWeightRegular];
    self.status.textColor = NxDim();
    self.status.lineBreakMode = NSLineBreakByTruncatingTail;
    self.status.frame = NSMakeRect(10, H - 38, leftW - 20, 26);
    self.status.autoresizingMask = NSViewMaxYMargin;
    [left addSubview:self.status];

    // ---- 中央 ----
    // モード帯 (shift 単押しで 文字入力 / クリックで置く を切替)。
    self.modeStrip = [[NxModeStrip alloc] initWithFrame:NSMakeRect(0, 0, centerW, 16)];
    self.modeStrip.controller = self;
    self.modeStrip.autoresizingMask = NSViewWidthSizable;
    [center addSubview:self.modeStrip];

    self.stack = [[NxCellStackView alloc] initWithFrame:NSMakeRect(0, 0, centerW, H)];
    self.stack.controller = self;
    self.stack.autoresizingMask = NSViewWidthSizable;
    self.cellScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 16, centerW, H - 16)];
    self.cellScroll.hasVerticalScroller = NO;
    self.cellScroll.hasHorizontalScroller = NO;
    self.cellScroll.autohidesScrollers = YES;
    self.cellScroll.drawsBackground = YES;
    self.cellScroll.backgroundColor = NxBg();
    self.cellScroll.documentView = self.stack;
    self.cellScroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    self.cellScroll.wantsLayer = YES;
    self.cellScroll.layer.borderWidth = 1;
    self.cellScroll.layer.borderColor = NxLine().CGColor;
    [center addSubview:self.cellScroll];

    // ---- 右 ----
    // 上から: タブ列 (Ctrl+Tab / Ctrl+Shift+Tab / Ctrl+数字) → ファイル名 → 行一覧
    self.tabBar = [[NxTabBar alloc] initWithFrame:NSMakeRect(0, 0, rightW, 24)];
    self.tabBar.controller = self;
    self.tabBar.autoresizingMask = NSViewWidthSizable;
    [right addSubview:self.tabBar];

    self.fileLabel = [NSTextField labelWithString:@"元ファイル"];
    self.fileLabel.font = [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightSemibold];
    self.fileLabel.textColor = NxText();
    self.fileLabel.lineBreakMode = NSLineBreakByTruncatingMiddle;
    self.fileLabel.frame = NSMakeRect(8, 32, rightW - 48, 22);
    self.fileLabel.autoresizingMask = NSViewWidthSizable;
    [right addSubview:self.fileLabel];

    self.fileDrag = [[NxFileDragHandle alloc] initWithFrame:
        NSMakeRect(rightW - 34, 30, 26, 26)];
    self.fileDrag.autoresizingMask = NSViewMinXMargin;
    [right addSubview:self.fileDrag];

    self.lineTable = [[NSTableView alloc] initWithFrame:NSMakeRect(0, 0, rightW, H - 64)];
    self.lineTable.dataSource = self;
    self.lineTable.delegate = self;
    self.lineTable.rowHeight = 16;
    self.lineTable.headerView = nil;
    self.lineTable.allowsMultipleSelection = YES;
    self.lineTable.allowsEmptySelection = YES;
    self.lineTable.usesAlternatingRowBackgroundColors = NO;
    NSTableColumn *lc = [[NSTableColumn alloc] initWithIdentifier:@"line"];
    lc.width = rightW;
    [self.lineTable addTableColumn:lc];
    [self.lineTable setDraggingSourceOperationMask:NSDragOperationCopy forLocal:YES];
    self.lineScroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 64, rightW, H - 64)];
    self.lineScroll.hasVerticalScroller = NO;
    self.lineScroll.hasHorizontalScroller = NO;
    self.lineScroll.autohidesScrollers = YES;
    self.lineScroll.documentView = self.lineTable;
    self.lineScroll.autoresizingMask = NSViewHeightSizable;
    self.lineScroll.wantsLayer = YES;
    self.lineScroll.layer.borderWidth = 1;
    self.lineScroll.layer.borderColor = NxLine().CGColor;
    [right addSubview:self.lineScroll];

    // ---- バックパック (独立フレーム) ----
    // よく使うコードを置く。ドラッグで中央セルへ取り出せる。
    self.backpackWindow = [[NxBackpackWindow alloc] init];
    self.backpackWindow.controller = self;
    self.backpackWindow.view.controller = self;
    [self.window addChildWindow:self.backpackWindow ordered:NSWindowAbove];
    NSRect mf = self.window.frame;
    NSRect bf = self.backpackWindow.frame;
    bf.origin.x = NSMaxX(mf) - NSWidth(bf) - 12;
    bf.origin.y = NSMaxY(mf) - NSHeight(bf) - 46;
    [self.backpackWindow setFrame:bf display:YES];
    [self.backpackWindow orderFront:nil];
    [self backpackReload];

    [self.window makeKeyAndOrderFront:nil];
}

/* フォルダを選ぶダイアログは角丸の標準パネルを使わず、自前の直線だけの枠にする。
   決めたフォルダは作業用フォルダ (ブラウザのチートの置き場) としても使う。 */
- (void)openFolderAction:(id)s {
    [self showWorkFolderPanel];
}

- (NSString *)workFolder {
    if (self.workPath.length) return self.workPath;
    NSString *d = [NSHomeDirectory() stringByAppendingPathComponent:@"Documents/作業用"];
    self.workPath = d;
    return d;
}

- (void)showWorkFolderPanel {
    if (!self.workPanel) {
        self.workPanel = [[NxWorkFolderPanel alloc] init];
        __weak NxEditorController *weakSelf = self;
        self.workPanel.onDone = ^(NSString *path) {
            NxEditorController *me = weakSelf;
            if (!me) return;
            [[NSFileManager defaultManager] createDirectoryAtPath:path
                                      withIntermediateDirectories:YES
                                                       attributes:nil
                                                            error:nil];
            me.workPath = path;
            me.rootPath = path;
            me.mapPath = nil;
            [me resetProject];
        };
    }
    [self.workPanel presentInWindow:self.window
                        defaultPath:[self workFolder]
                             recent:@[self.workPath ?: @"",
                                      [NSHomeDirectory() stringByAppendingPathComponent:@"Documents"]]];
}

- (void)resetProject {
    for (NxCellView *v in [self.stack.cellViews copy]) [self.stack removeCellView:v];
    [self.cells removeAllObjects];
    _nodeAlive.clear();
    _visibleNodeIndexes.clear();
    delete _project;
    _project = nullptr;
    [self loadProject];
}

- (void)launchLegacy:(id)s {
    NSString *exe = [[NSBundle mainBundle] executablePath];
    NSString *ui = [[exe stringByDeletingLastPathComponent]
                    stringByAppendingPathComponent:@"neodax-ui"];
    if (![[NSFileManager defaultManager] fileExistsAtPath:ui]) {
        self.status.stringValue = @"neodax-ui が見つかりません";
        return;
    }
    NSTask *t = [[NSTask alloc] init];
    t.executableURL = [NSURL fileURLWithPath:ui];
    t.arguments = @[];
    @try { [t launch]; }
    @catch (NSException *e) { self.status.stringValue = e.reason ?: @"起動できません"; }
}

- (void)loadProject {
    delete _project;
    _project = new nxedit::Project();
    _nodeAlive.clear();
    self.cells = [NSMutableArray array];

    std::string err;
    std::string map = self.mapPath.length ? self.mapPath.UTF8String : "";
    if (!_project->open(self.rootPath.UTF8String, map, err)) {
        self.status.stringValue = [NSString stringWithFormat:@"解析できない: %s", err.c_str()];
        self.loaded = NO;
        return;
    }
    _nodeAlive.assign(_project->nodes().size(), true);
    self.loaded = YES;
    [self reloadNodeTable];
    [self reloadFileBox];
    [self showFileId:1 line:1];

    // 必要なノードを最初からセルとして並べる。
    for (NSInteger i = 0; i < (NSInteger)_project->nodes().size(); i++) {
        if (_nodeAlive[(size_t)i]) [self appendNodeCell:i atIndex:-1];
    }
    self.titleBar.label.stringValue = [NSString stringWithFormat:
        @"neodax editor — %ld nodes / %ld files",
        (long)_project->nodes().size(), (long)_project->files().size()];
    self.status.stringValue = [NSString stringWithFormat:
        @"nodes=%ld files=%ld  Ctrl+Enter=元ファイル",
        (long)_project->nodes().size(), (long)_project->files().size()];
}

- (void)reloadNodeTable {
    _visibleNodeIndexes.clear();
    if (!_project) { [self.nodeTable reloadData]; return; }
    NSString *q = NxTrim(self.searchBox.textValue);
    std::string qs = q.length ? q.lowercaseString.UTF8String : "";
    for (NSInteger i = 0; i < (NSInteger)_project->nodes().size(); i++) {
        if (!_nodeAlive[(size_t)i]) continue;
        const nxedit::Node &n = _project->nodes()[(size_t)i];
        if (!qs.empty()) {
            std::string hay = n.key + "\t" + n.name + "\t" + n.file + "\t" +
                              std::to_string(n.line) + "\t" + n.contract;
            std::transform(hay.begin(), hay.end(), hay.begin(),
                           [](unsigned char c) { return (char)std::tolower(c); });
            if (hay.find(qs) == std::string::npos) continue;
        }
        _visibleNodeIndexes.push_back(i);
    }
    [self.nodeTable reloadData];
}

- (void)reloadFileBox {
    if (!_project) return;
    self.fileBox.field.placeholderString = [NSString stringWithFormat:
        @"ファイル番号 1-%ld で開く", (long)_project->files().size()];
}

- (void)saveClicked:(id)s {
    [self saveAll];
}

- (void)saveAllAction:(id)s {
    [self saveAll];
}

- (void)searchChanged:(id)s {
    [self reloadNodeTable];
}

- (void)fileBoxChanged:(id)s {
    NSString *v = NxTrim(self.fileBox.textValue);
    if (!v.length) return;
    NSInteger fid = v.integerValue;
    if (fid <= 0) {
        // "3\tpath" の形なら先頭の番号を使う。
        NSString *first = [v componentsSeparatedByString:@"\t"].firstObject;
        fid = first.integerValue;
    }
    if (fid > 0) [self showFileId:fid line:1];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView *)tv {
    if (tv == self.nodeTable) return (NSInteger)_visibleNodeIndexes.size();
    if (tv == self.lineTable) {
        if (!_project) return 0;
        const nxedit::SourceFile *f = _project->file_by_id((int)self.currentFileId);
        return f ? (NSInteger)f->lines.size() : 0;
    }
    return 0;
}

- (NSView *)tableView:(NSTableView *)tv viewForTableColumn:(NSTableColumn *)col row:(NSInteger)row {
    if (tv == self.nodeTable) {
        NSTableCellView *c = [tv makeViewWithIdentifier:@"ncell" owner:self];
        if (!c) {
            c = [[NSTableCellView alloc] initWithFrame:NSMakeRect(0, 0, 270, 46)];
            c.identifier = @"ncell";
            NSTextField *a = [[NSTextField alloc] initWithFrame:NSMakeRect(8, 24, 254, 16)];
            a.editable = NO; a.bordered = NO; a.drawsBackground = NO; a.tag = 1;
            a.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightSemibold];
            a.textColor = NxText();
            [c addSubview:a];
            NSTextField *b = [[NSTextField alloc] initWithFrame:NSMakeRect(8, 8, 254, 14)];
            b.editable = NO; b.bordered = NO; b.drawsBackground = NO; b.tag = 2;
            b.font = [NSFont monospacedSystemFontOfSize:9 weight:NSFontWeightRegular];
            b.textColor = NxDim();
            [c addSubview:b];
            c.textField = a;
        }
        if (row < 0 || row >= (NSInteger)_visibleNodeIndexes.size()) return c;
        NSInteger idx = _visibleNodeIndexes[(size_t)row];
        const nxedit::Node &n = _project->nodes()[(size_t)idx];
        NSTextField *a = [c viewWithTag:1];
        NSTextField *b = [c viewWithTag:2];
        a.stringValue = [NSString stringWithFormat:@"%s  %s", n.key.c_str(), n.name.c_str()];
        b.stringValue = [NSString stringWithFormat:@"%s:%d  [%s]",
                         n.file.c_str(), n.line, n.confidence.c_str()];
        return c;
    }

    NSTableCellView *c = [tv makeViewWithIdentifier:@"lcell" owner:self];
    if (!c) {
        c = [[NSTableCellView alloc] initWithFrame:NSMakeRect(0, 0, 380, 16)];
        c.identifier = @"lcell";
        NSTextField *a = [[NSTextField alloc] initWithFrame:NSMakeRect(4, 0, 370, 16)];
        a.editable = NO; a.bordered = NO; a.drawsBackground = NO; a.tag = 1;
        a.font = [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightRegular];
        a.lineBreakMode = NSLineBreakByClipping;
        [c addSubview:a];
        c.textField = a;
    }
    c.textField.attributedStringValue = [[NSAttributedString alloc] initWithString:@""];
    if (_project) {
        const nxedit::SourceFile *f = _project->file_by_id((int)self.currentFileId);
        if (f && row >= 0 && row < (NSInteger)f->lines.size()) {
            NSString *ln = [NSString stringWithFormat:@"%5ld ", (long)row + 1];
            NSString *code = [NSString stringWithFormat:@"│ %s", f->lines[(size_t)row].c_str()];
            NSMutableAttributedString *as = [[NSMutableAttributedString alloc] init];
            NSDictionary *numAttr = @{NSForegroundColorAttributeName: NxDim(),
                                      NSFontAttributeName: [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightRegular]};
            NSDictionary *codeAttr = @{NSForegroundColorAttributeName: NxText(),
                                       NSFontAttributeName: [NSFont monospacedSystemFontOfSize:10 weight:NSFontWeightRegular]};
            [as appendAttributedString:[[NSAttributedString alloc] initWithString:ln attributes:numAttr]];
            [as appendAttributedString:[[NSAttributedString alloc] initWithString:code attributes:codeAttr]];
            c.textField.attributedStringValue = as;
        }
    }
    return c;
}

- (NSTableRowView *)tableView:(NSTableView *)tv rowViewForRow:(NSInteger)row {
    NxSquareRowView *v = [[NxSquareRowView alloc] initWithFrame:NSMakeRect(0, 0, tv.bounds.size.width, tv.rowHeight)];
    return v;
}

- (void)tableViewSelectionDidChange:(NSNotification *)note {
    if (note.object != self.nodeTable) return;
    NSInteger row = self.nodeTable.selectedRow;
    if (row < 0 || row >= (NSInteger)_visibleNodeIndexes.size()) return;
    [self showNodeAtIndex:_visibleNodeIndexes[(size_t)row]];
}

- (id<NSPasteboardWriting>)tableView:(NSTableView *)tv
                pasteboardWriterForRow:(NSInteger)row {
    if (tv != self.lineTable || !_project) return nil;
    const nxedit::SourceFile *f = _project->file_by_id((int)self.currentFileId);
    if (!f) return nil;
    NSPasteboardItem *item = [[NSPasteboardItem alloc] init];
    NSString *v = [NSString stringWithFormat:@"%s\n%ld", f->path.c_str(), (long)row];
    [item setString:v forType:NxLinePasteboardType];
    return item;
}

- (void)showFileId:(NSInteger)fid line:(NSInteger)line {
    if (!_project) return;
    const nxedit::SourceFile *f = _project->file_by_id((int)fid);
    if (!f) return;
    self.currentFileId = fid;
    self.fileLabel.stringValue = [NSString stringWithFormat:@"[%d] %s",
                                  f->id, f->path.c_str()];
    self.fileDrag.path = [NSString stringWithUTF8String:f->path.c_str()];
    [self.lineTable reloadData];
    if (line > 0 && line <= (NSInteger)f->lines.size()) {
        [self.lineTable selectRowIndexes:[NSIndexSet indexSetWithIndex:(NSUInteger)(line - 1)]
                    byExtendingSelection:NO];
        [self.lineTable scrollRowToVisible:(NSInteger)(line - 1)];
    }
    [self.fileBox setTextValue:[NSString stringWithFormat:@"%d", f->id]];
    if (self.tabBar && self.tabBar.files.count &&
        self.tabBar.files[(NSUInteger)self.tabBar.current].integerValue != fid) {
        [self.tabBar openFileId:fid];
    }
}

/* 検証は neodax 本体の node-verify に任せる (判定を 2 か所に持たない)。
   ここではコマンドを組み立てて呼び、結果をステータス行に出すだけ。 */
/* neodax 側のコマンドを 1 本だけ呼び、結果の行を返す共通の入口。
   判定も修復も neodax 本体が持つ。ここは起動と表示だけ。 */
- (NSString *)runTool:(NSArray<NSString *> *)args {
    NSString *tool = [[NSBundle mainBundle] pathForResource:@"neodax-ui" ofType:nil];
    if (!tool) {
        NSString *exe = [[NSBundle mainBundle] executablePath] ?: @"";
        NSString *cand = [[exe stringByDeletingLastPathComponent]
            stringByAppendingPathComponent:@"neodax-ui"];
        if ([[NSFileManager defaultManager] isExecutableFileAtPath:cand]) tool = cand;
    }
    if (!tool) tool = @"./bin/neodax-ui";
    if (!_project) return @"";
    NSString *dir = [NSString stringWithUTF8String:_project->root().c_str()];
    NSTask *t = [[NSTask alloc] init];
    t.executableURL = [NSURL fileURLWithPath:tool];
    NSMutableArray<NSString *> *full = [NSMutableArray arrayWithObject:args.firstObject ?: @""];
    [full addObjectsFromArray:[args subarrayWithRange:NSMakeRange(1, args.count - 1)]];
    [full addObjectsFromArray:@[@"--dir", dir]];
    if (args.count > 1 && [args[1] isEqualToString:@"node-verify"]) {
        [full addObjectsFromArray:@[@"--example", self.lastVerified ?: @""]];
    }
    t.arguments = full;
    NSPipe *pipe = [NSPipe pipe];
    t.standardOutput = pipe;
    t.standardError = [NSPipe pipe];
    @try {
        [t launchAndReturnError:nil];
        [t waitUntilExit];
    } @catch (NSException *e) {
        return @"";
    }
    NSData *d = [pipe.fileHandleForReading readDataToEndOfFile];
    return [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding] ?: @"";
}

/* ノードが変わったら自動で: 検証 → 合わなければ修復 (neodax の fix) → 再検証
   → それでも通らなければ vibe に手順を組ませる。人は何も押さない。
   同じ並びでは 1 回だけ走る (二重処理をしない)。 */
- (void)runVerifyWithExample:(NSString *)example {
    NSString *verdict = [self autoAnalyzeFor:example];
    self.status.stringValue = verdict.length ? verdict : @"分析: 結果なし";
}

/* 分析の段取りはここ 1 箇所だけ。呼ぶ側は結果だけ受け取る。 */
- (NSString *)autoAnalyzeFor:(NSString *)example {
    if (!example.length) return @"";

    /* 1) まず検算。 */
    NSString *out = [self runTool:@[@"node-verify", @"node-verify", example]];
    NSString *verdict = [self lastLine:out prefix:@"VERDICT"];

    /* 2) 合わなければ neodax に直させる。直したら読み直す。 */
    if (verdict.length && ![verdict containsString:@"FIT"]) {
        NSString *fix = [self runTool:@[@"node-fix", @"node-fix", example]];
        [self resetProject];   /* 直した結果を画面とモデルに反映する */
        NSString *after = [self runTool:@[@"node-verify", @"node-verify", example]];
        NSString *v2 = [self lastLine:after prefix:@"VERDICT"];
        if (v2.length) verdict = v2;
        NSString *head = [self lastLine:fix prefix:@"FIX"];
        if (head.length) return [NSString stringWithFormat:@"修復: %@  →  %@", head, verdict];
        return verdict;
    }

    /* 3) まだ通らなければ、手順そのものを組ませる (vibe)。 */
    if (verdict.length && ![verdict containsString:@"FIT"]) {
        NSString *dir = [NSString stringWithUTF8String:_project ? _project->root().c_str() : "/"];
        NSString *spec = [self specForNodeDir:dir];
        if (spec.length) {
            NSString *v = [self runTool:@[@"vibe", @"vibe", @"--spec", spec]];
            NSString *pv = [self lastLine:v prefix:@"PICK"];
            if (pv.length) return [NSString stringWithFormat:@"%@  /  %@", verdict, pv];
        }
    }
    return verdict;
}

/* 作業フォルダのノードを、vibe が読む 1 行形式に直す。 */
- (NSString *)specForNodeDir:(NSString *)dir {
    NSString *node = [dir stringByAppendingPathComponent:@"ui.node"];
    NSString *tsv = [dir stringByAppendingPathComponent:@"ui.tsv"];
    NSMutableString *spec = [NSMutableString string];
    NSString *a = [NSString stringWithContentsOfFile:node encoding:NSUTF8StringEncoding error:nil];
    NSString *b = [NSString stringWithContentsOfFile:tsv encoding:NSUTF8StringEncoding error:nil];
    for (NSString *src in @[a ?: @"", b ?: @""]) {
        for (NSString *line in [src componentsSeparatedByString:@"\n"]) {
            if (!line.length) continue;
            if ([line hasPrefix:@"node "]) {
                NSArray *f = [line componentsSeparatedByString:@" "];
                if (f.count >= 4) {
                    /* node <id> <kind> <label> → "step <id> <label>" */
                    NSString *rest = [[f subarrayWithRange:NSMakeRange(3, f.count - 3)]
                                      componentsJoinedByString:@" "];
                    [spec appendFormat:@"step %@ %@\n", f[1], rest];
                }
            } else if ([line hasPrefix:@"link "]) {
                NSArray *f = [line componentsSeparatedByString:@" "];
                if (f.count >= 4 && [f[2] isEqualToString:@"next"])
                    [spec appendFormat:@"flow-@%@ %@\n", f[1], f[3]];
            } else if ([line rangeOfString:@"\t"].location != NSNotFound) {
                NSArray *f = [line componentsSeparatedByString:@"\t"];
                if (f.count >= 3) [spec appendFormat:@"step %@ %@\n", f[1], f[2]];
            }
        }
    }
    return spec;
}

/* 出力から 1 行だけ拾う。 */
- (NSString *)lastLine:(NSString *)out prefix:(NSString *)prefix {
    NSString *hit = @"";
    for (NSString *l in [out componentsSeparatedByString:@"\n"])
        if ([l hasPrefix:prefix]) hit = l;
    return hit;
}

- (void)focusSearchCell {
    [self.window makeFirstResponder:self.searchBox.field];
    [self.searchBox.field selectText:nil];
}

- (void)focusFileCell {
    [self.window makeFirstResponder:self.fileBox.field];
    [self.fileBox.field selectText:nil];
}

/* 手順の検証 (node-verify) をキーボードから呼ぶ。
   模範例は今のセルの並びから作るので、引数を打たなくてよい。 */

// ---- その場コマンド (編集中のテキストの上でキーを打つだけで移動する) ----
//
// モード切替を挟まない。":" を押した瞬間だけ入力バッファに切り替わり、
// 数字を打って Enter で確定、Esc で取り消し。それ以外の状態は持たないので、
// テキスト編集中でも「1 操作 + 数字」で移動できる。
//
// 解決規則: 対象を 1 文字目、番号を後ろに書く。番号 0 は「元ファイル」。
//   :7      … ファイル 7 を元ファイル欄で開く
//   :t3     … 3 番目のタブへ (番号はタブの並び順)
//   :c2     … 2 番目のセルへ
//   :n12    … ノード 12 のセルへ
//   :s<語>  … ノード絞り込みへ (語は空でもよい)
- (void)commandClear {
    self.cmd = [NSMutableString string];
    self.cmdOpen = NO;
    self.cmdLabel.stringValue = @"";
}

- (void)commandShow {
    NSString *hint = @":  7=ファイル / t3=タブ / c2=セル / n12=ノード / s=検索";
    self.cmdLabel.stringValue = self.cmdOpen
        ? [@":" stringByAppendingString:self.cmd]
        : hint;
}

- (void)commandKey:(NSString *)ch keyCode:(unsigned short)code ctrl:(BOOL)ctrl {
    (void)ctrl;
    if (!self.cmd) [self commandClear];
    if (code == 53) { [self commandClear]; [self commandShow]; return; }           // Esc
    if (code == 36 || code == 76) { [self commandFlush]; return; }                  // Enter
    if (code == 51) {                                                               // 削除
        if (!self.cmd.length) { self.cmdOpen = NO; [self commandShow]; return; }
        [self.cmd deleteCharactersInRange:NSMakeRange(self.cmd.length - 1, 1)];
        [self commandShow];
        return;
    }
    if (!ch.length) return;
    if (!self.cmdOpen) {
        if (![ch isEqualToString:@":"]) return;   // ":" 以外では始めない (誤爆防止)
        self.cmdOpen = YES;
        [self.cmd setString:@""];
        [self commandShow];
        return;
    }
    [self.cmd appendString:ch];
    [self commandShow];
}

/* 音を鳴らす。AVFoundation のプレイヤー 1 個を使い回す。
   再生中にもう一度 :p すると止める (トグルの 1 操作だけ)。 */
- (void)deskPlay:(NSString *)path {
    if (!path.length) {
        if (self.player.isPlaying) [self.player pause];
        self.status.stringValue = @"再生: 停止";
        return;
    }
    NSString *full = [path hasPrefix:@"/"] ? path
        : [[NSString stringWithUTF8String:_project ? _project->root().c_str() : "/"]
              stringByAppendingPathComponent:path];
    NSError *err = nil;
    AVAudioPlayer *pl = [[AVAudioPlayer alloc] initWithContentsOfURL:
        [NSURL fileURLWithPath:full] error:&err];
    if (!pl) { self.status.stringValue = @"再生できません"; return; }
    self.player = pl;
    [self.player play];
    self.status.stringValue = [NSString stringWithFormat:@"再生: %@",
                               full.lastPathComponent];
}

/* 別アプリで開くミニマルな代わり。
   ブラウザなら HTML を取り込んで右ペインに、楽譜なら中身の XML を、
   PDF ならページ数を出す。実際のアプリは起動しない (状態だけ読む)。 */
- (void)deskOpen:(NSString *)path {
    if (!path.length) { NSBeep(); return; }
    NSString *full = [path hasPrefix:@"/"] ? path
        : [[NSString stringWithUTF8String:_project ? _project->root().c_str() : "/"]
              stringByAppendingPathComponent:path];
    NSString *out = [self runTool:@[@"desk-open", @"desk-open", full]];
    self.status.stringValue = out.length ? out : @"開けません";
}

- (void)deskDump {
    self.status.stringValue = [self runTool:@[@"desk-dump", @"desk-dump", @""]];
}

- (void)commandSelectCell:(NSInteger)num {
    NSMutableArray<NxCellView *> *vs = self.stack.cellViews;
    if (!vs.count) { NSBeep(); return; }
    NSInteger i = num > 0 ? num - 1 : 0;
    if (i >= (NSInteger)vs.count) i = (NSInteger)vs.count - 1;
    [self.window makeFirstResponder:vs[(NSUInteger)i].textView];
}

- (void)commandFlush {
    NSString *buf = [self.cmd copy];
    BOOL open = self.cmdOpen;
    [self commandClear];
    [self commandShow];
    if (!open) return;
    [self commandRun:buf];
}

- (void)commandRun:(NSString *)body {
    unichar head = body.length ? [body characterAtIndex:0] : (unichar)'s';
    NSString *arg = body.length > 1 ? [body substringFromIndex:1] : @"";
    NSInteger num = [arg integerValue];
    char h = (char)head;

    // クロスプレイ: テキスト編集中にそのまま音とブラウザと楽譜を触る。
    if (h == 'p') { [self deskPlay:arg]; return; }       // :p<パス>  音を鳴らす
    if (h == 'o') { [self deskOpen:arg]; return; }       // :o<パス>  別アプリのつもりで開く
    if (h == 'd') { [self deskDump]; return; }           // :d        机の中身
    if (h == 't') {
        [self.tabBar selectIndex:(num > 0 ? num - 1 : 0)];
        return;
    }
    if (h == 'c') { [self commandSelectCell:num]; return; }
    if (h == 'n') {
        if (num < 0 || num >= (NSInteger)_visibleNodeIndexes.size()) { NSBeep(); return; }
        [self showNodeAtIndex:_visibleNodeIndexes[(NSUInteger)num]];
        return;
    }
    if (h == 's') {
        [self focusSearchCell];
        if (arg.length) {
            self.searchBox.field.stringValue = arg;
            [self searchChanged:self.searchBox.field];
        }
        return;
    }
    if (num > 0) [self showFileId:num line:0];
    else NSBeep();
}

/* ---- 総覧: 対象ごとの 1 行 ----
   title は出す文字、file/line は飛び先 (手順には無い)、
   slashName は差し込む / コマンドの名前。 */
- (NSArray<NSDictionary *> *)overviewItems {
    if (!_project) return @[];
    NSMutableArray<NSDictionary *> *out = [NSMutableArray array];
    if (self.overviewCategory == 0) {
        for (const nxedit::Node &n : _project->nodes()) {
            [out addObject:@{
                @"title": [NSString stringWithFormat:@"%s @ %s:%d",
                           n.name.c_str(), n.file.c_str(), n.line],
                @"file": [NSString stringWithUTF8String:n.file.c_str()],
                @"line": @(n.line)}];
        }
    } else if (self.overviewCategory == 1) {
        for (const nxedit::Symbol &s : _project->symbols()) {
            [out addObject:@{
                @"title": [NSString stringWithFormat:@"%s (%s) %s:%d-%d",
                           s.name.c_str(),
                           s.kind == nxedit::Symbol::ClassLike ? "class" : "fn",
                           s.file.c_str(), s.start_line, s.end_line],
                @"file": [NSString stringWithUTF8String:s.file.c_str()],
                @"line": @(s.start_line)}];
        }
    } else {
        for (const nxedit::SlashCmd &s : _project->slash()) {
            [out addObject:@{
                @"title": [NSString stringWithFormat:@"/%s %s",
                           s.name.c_str(), s.desc.c_str()],
                @"slashName": [NSString stringWithUTF8String:s.name.c_str()]}];
        }
    }
    return out;
}

- (void)overviewSelectRow:(NSInteger)i {
    NSArray<NSDictionary *> *items = [self overviewItems];
    if (i < 0 || i >= (NSInteger)items.count) return;
    NSDictionary *d = items[(NSUInteger)i];
    NSString *file = d[@"file"];
    if (file.length) {
        int fid = _project->file_id(file.UTF8String);
        if (fid > 0) [self showFileId:fid line:[d[@"line"] integerValue]];
        return;
    }
    // 手順の行: アクティブなセルへ / コマンドの名前を差し込む (Enter で展開)
    NSString *name = d[@"slashName"];
    if (name.length && self.activeCode) {
        [self insertSnippet:[@"/" stringByAppendingString:name]
                    atIndex:self.activeCode.selectedRange.location
                 inTextView:self.activeCode];
        self.status.stringValue = [NSString stringWithFormat:@"/%@ — Enter で展開", name];
    }
}

- (void)toggleOverview {
    if (!self.overviewWindow) {
        self.overviewWindow = [[NxOverviewWindow alloc] init];
        self.overviewWindow.controller = self;
        self.overviewWindow.view.controller = self;
        [self.window addChildWindow:self.overviewWindow ordered:NSWindowAbove];
        NSRect mf = self.window.frame;
        NSRect bf = self.overviewWindow.frame;
        bf.origin.x = mf.origin.x + 12;
        bf.origin.y = NSMaxY(mf) - NSHeight(bf) - 46;
        [self.overviewWindow setFrame:bf display:YES];
    }
    if (self.overviewWindow.isVisible) {
        [self.overviewWindow orderOut:nil];
    } else {
        [self.overviewWindow.view reloadItems];
        [self.overviewWindow orderFront:nil];
    }
}

/* ---- / コマンド (coding 中に「/」で呼ぶ) ----
   表は <root>/gui/editor/slash.tsv。1 行 = 名前 \t 種類 \t 展開/コマンド \t 説明。
   ins はセルのその行を展開で置き換え、cmd は root で既存のコマンドを
   1 行実行する (ビルドや vibe も呼ぶ先は既存の経路)。 */
- (BOOL)trySlashInTextView:(NxCodeTextView *)tv {
    if (!_project || !tv) return NO;
    NSRange sel = tv.selectedRange;
    NSInteger lineInCell = NxLineIndex(tv.string, sel.location);
    NSInteger start = NxLineStart(tv.string, lineInCell);
    NSRange lr = [tv.string lineRangeForRange:NSMakeRange(start, 0)];
    NSInteger end = NSMaxRange(lr);
    NSString *line = [tv.string substringWithRange:NSMakeRange(start, end - start)];
    if (![line hasPrefix:@"/"]) return NO;

    NSString *body = [line substringFromIndex:1];
    NSArray *tok = [body componentsSeparatedByString:@" "];
    NSString *name = tok.firstObject ?: @"";
    NSString *args = tok.count > 1
        ? [body substringFromIndex:name.length + 1] : @"";
    const nxedit::SlashCmd *hit = nullptr;
    for (const nxedit::SlashCmd &s : _project->slash())
        if ([name isEqualToString:[NSString stringWithUTF8String:s.name.c_str()]]) {
            hit = &s;
            break;
        }
    if (!hit) {
        NSMutableString *list = [NSMutableString string];
        for (const nxedit::SlashCmd &s : _project->slash())
            [list appendFormat:@"/%s ", s.name.c_str()];
        self.status.stringValue = [NSString stringWithFormat:@"未知の /%@ — 使える: %@",
                                   name, list];
        NSBeep();
        return YES;
    }

    if (hit->kind == "cmd") {
        // cmd 行の %s は残りの引数で置き換える (vibe --spec <語> など)
        NSString *cmdLine = [NSString stringWithUTF8String:hit->body.c_str()];
        cmdLine = [cmdLine stringByReplacingOccurrencesOfString:@"%s" withString:args];
        [self runRootLine:cmdLine];
        return YES;
    }

    // ins: その行を展開で置き換える (\n は本物の改行に)
    NSString *exp = [NSString stringWithUTF8String:hit->body.c_str()];
    exp = [exp stringByReplacingOccurrencesOfString:@"\\n" withString:@"\n"];
    [tv replaceCharactersInRange:NSMakeRange(start, end - start) withString:exp];
    return YES;
}

/* root で 1 行実行。呼ぶ先は既存のコマンド (build.sh / bin/neodax-ui) で、
   ここは「1 行を動かす」だけの受け皿。出力は状態欄に出す。 */
- (void)runRootLine:(NSString *)line {
    if (!_project) return;
    NSString *dir = [NSString stringWithUTF8String:_project->root().c_str()];
    NSTask *t = [[NSTask alloc] init];
    t.executableURL = [NSURL fileURLWithPath:@"/bin/bash"];
    t.arguments = @[@"-c", line];
    t.currentDirectoryURL = [NSURL fileURLWithPath:dir];
    NSPipe *pipe = [NSPipe pipe];
    t.standardOutput = pipe;
    t.standardError = pipe;
    self.status.stringValue = [NSString stringWithFormat:@"実行中: %@", line];
    [t launchAndReturnError:nil];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
        NSData *d = [pipe.fileHandleForReading readDataToEndOfFile];
        [t waitUntilExit];
        NSString *out = [[NSString alloc] initWithData:d encoding:NSUTF8StringEncoding] ?: @"";
        dispatch_async(dispatch_get_main_queue(), ^{
            self.status.stringValue = [NSString stringWithFormat:@"%@%@",
                out.length ? out : @"(出力なし)",
                t.terminationStatus == 0 ? @"" : @"\n(異常終了)"];
        });
    });
}

/* 検証は「人が呼ぶ」ものではなく「ノードが変わったら勝手に走る」もの。
   セルの並びが変わるたびに呼ばれる (cellTextChanged / セル追加削除) ので、
   手で Ctrl+R を押す必要はない。同じ並びでは二重に走らせない。 */
- (void)verifyCurrent {
    NSMutableArray<NSString *> *ids = [NSMutableArray array];
    for (id obj in self.stack.cellViews) {
        NxEditorCell *c = ((NxCellView *)obj).cell;
        if (c.nodeIndex < 0 || !_project) continue;
        if ((size_t)c.nodeIndex >= _project->nodes().size()) continue;
        const nxedit::Node &n = _project->nodes()[(size_t)c.nodeIndex];
        [ids addObject:[NSString stringWithUTF8String:n.key.c_str()]];
    }
    if (!ids.count) return;
    NSString *seq = [ids componentsJoinedByString:@" -> "];
    if ([seq isEqualToString:self.lastVerified]) return;   // 変化なし
    self.lastVerified = seq;
    [self runVerifyWithExample:seq];
}

- (void)nextFileTab { [self.tabBar selectOffset:1]; }
- (void)prevFileTab { [self.tabBar selectOffset:-1]; }

- (NxEditorCell *)cellForNodeIndex:(NSInteger)idx {
    const nxedit::Node &n = _project->nodes()[(size_t)idx];
    int s = 0, e = 0;
    _project->node_range(n, s, e);
    NxEditorCell *c = [[NxEditorCell alloc] init];
    c.kind = NxCellNode;
    c.title = [NSString stringWithFormat:@"%s  %s", n.key.c_str(), n.name.c_str()];
    c.subtitle = [NSString stringWithFormat:@"%s:%d  body %d-%d  [%s]",
                  n.file.c_str(), n.line, s, e, n.confidence.c_str()];
    c.file = [NSString stringWithUTF8String:n.file.c_str()];
    c.startLine = s;
    c.endLine = e;
    c.nodeIndex = idx;
    c.originalText = [NSString stringWithFormat:@"%s",
        _project->range_text(n.file, s, e).c_str()];
    return c;
}

- (NxCellView *)appendNodeCell:(NSInteger)idx atIndex:(NSInteger)at {
    NxEditorCell *c = [self cellForNodeIndex:idx];
    return [self addCell:c atIndex:at];
}

- (NxCellView *)addCell:(NxEditorCell *)c atIndex:(NSInteger)at {
    if (at < 0) at = (NSInteger)self.cells.count;
    NxCellView *v = [[NxCellView alloc] initWithCell:c controller:self];
    [self.cells insertObject:c atIndex:(NSUInteger)at];
    [self.stack insertCellView:v atIndex:at];
    [self.stack relayout];
    return v;
}

- (void)scrollToCellView:(NxCellView *)v {
    [self.stack layoutSubtreeIfNeeded];
    [self.stack scrollRectToVisible:v.frame];
    [self.window makeFirstResponder:v.textView];
}

- (void)showNodeAtIndex:(NSInteger)idx {
    for (NxCellView *v in self.stack.cellViews) {
        if (v.cell.nodeIndex == idx && v.cell.kind == NxCellNode) {
            [self scrollToCellView:v];
            return;
        }
    }
    NxCellView *v = [self appendNodeCell:idx atIndex:-1];
    [self scrollToCellView:v];
}

- (void)focusCellFromTextView:(NxCodeTextView *)tv delta:(NSInteger)delta {
    NSInteger i = -1;
    for (NSInteger k = 0; k < (NSInteger)self.stack.cellViews.count; k++)
        if (self.stack.cellViews[(NSUInteger)k].textView == tv) { i = k; break; }
    if (i < 0) return;
    NSInteger j = i + delta;
    if (j < 0 || j >= (NSInteger)self.stack.cellViews.count) {
        NSBeep();
        return;
    }
    NxCellView *next = self.stack.cellViews[(NSUInteger)j];
    NSTextView *ntv = next.textView;
    NSRange sel = tv.selectedRange;
    NSInteger line = NxLineIndex(tv.string, sel.location);
    NSInteger col = (NSInteger)(sel.location - NxLineStart(tv.string, line));
    NSInteger targetLine = delta > 0 ? 0 : NxLineCount(ntv.string) - 1;
    NSInteger targetCol = std::min<NSInteger>(col, NxLineLength(ntv.string, targetLine));
    NSUInteger loc = NxLineStart(ntv.string, targetLine) + (NSUInteger)targetCol;
    [self.window makeFirstResponder:ntv];
    [ntv setSelectedRange:NSMakeRange(loc, 0)];
    [self.stack scrollRectToVisible:next.frame];
}

- (void)addSemanticCellForTextView:(NxCodeTextView *)tv above:(BOOL)above {
    if (!tv.cell || !_project) return;
    NSRange sel = tv.selectedRange;
    NSInteger lineInCell = NxLineIndex(tv.string, sel.location);
    NSInteger col = (NSInteger)(sel.location - NxLineStart(tv.string, lineInCell)) + 1;
    NSInteger line = tv.cell.startLine + lineInCell;
    const nxedit::Symbol *s = _project->symbol_for_position(tv.cell.file.UTF8String, (int)line, (int)col);
    if (!s) return;

    NxEditorCell *c = [[NxEditorCell alloc] init];
    c.kind = NxCellDerived;
    c.title = [NSString stringWithFormat:@"%s  (%s)", s->name.c_str(),
               s->kind == nxedit::Symbol::Function ? "function" : "class/block"];
    c.subtitle = [NSString stringWithFormat:@"%s:%d-%d  Esc で削除",
                  tv.cell.file.UTF8String, s->start_line, s->end_line];
    c.file = tv.cell.file;
    c.startLine = s->start_line;
    c.endLine = s->end_line;
    c.nodeIndex = -1;
    c.originalText = [NSString stringWithFormat:@"%s",
        _project->range_text(tv.cell.file.UTF8String, s->start_line, s->end_line).c_str()];

    NSInteger i = -1;
    for (NSInteger k = 0; k < (NSInteger)self.stack.cellViews.count; k++)
        if (self.stack.cellViews[(NSUInteger)k].textView == tv) { i = k; break; }
    if (i < 0) return;
    NSInteger at = above ? i : i + 1;
    NxCellView *v = [self addCell:c atIndex:at];
    [self scrollToCellView:v];
}

- (void)cellTextChanged:(NxCodeTextView *)tv {
    if (!tv.cell) return;
    [self.stack relayout];
    if (NxTrim(tv.string).length == 0) {
        dispatch_async(dispatch_get_main_queue(), ^{
            if (NxTrim(tv.string).length == 0) [self removeCellViewForTextView:tv];
        });
        return;
    }
    /* 人が何も押さなくても、ノードの変化だけで分析が走る。
       編集の途中で走らないよう、打鍵が落ち着いてから 1 回だけ。 */
    [self scheduleVerify];
}

/* 連続した打鍵をまとめて 1 回にする (二重処理をしない)。 */
- (void)scheduleVerify {
    [NSObject cancelPreviousPerformRequestsWithTarget:self
                                             selector:@selector(verifyCurrent)
                                               object:nil];
    [self performSelector:@selector(verifyCurrent) withObject:nil afterDelay:0.6];
}

- (void)textDidChange:(NSNotification *)note {
    if ([note.object isKindOfClass:[NxCodeTextView class]])
        [self cellTextChanged:(NxCodeTextView *)note.object];
}

- (void)removeCellViewForTextView:(NxCodeTextView *)tv {
    NSInteger i = -1;
    for (NSInteger k = 0; k < (NSInteger)self.stack.cellViews.count; k++)
        if (self.stack.cellViews[(NSUInteger)k].textView == tv) { i = k; break; }
    if (i < 0) return;
    NxCellView *v = self.stack.cellViews[(NSUInteger)i];
    NxEditorCell *c = v.cell;
    if (c.kind == NxCellNode && c.nodeIndex >= 0 && c.nodeIndex < (NSInteger)_nodeAlive.size()) {
        _nodeAlive[(size_t)c.nodeIndex] = false;
        [self reloadNodeTable];
    }
    [self.cells removeObject:c];
    [self.stack removeCellView:v];
    self.status.stringValue = @"セルを削除しました";
    /* 消したこともノードの変化。ここでも勝手に分析し直す。 */
    [self scheduleVerify];
}

- (NSInteger)insertIndexForDrop:(NSPoint)p {
    NSPoint local = [self.stack convertPoint:p fromView:nil];
    return [self.stack insertionIndexForPoint:local];
}

- (void)acceptDropItems:(NSArray<NSPasteboardItem *> *)items atIndex:(NSInteger)idx {
    if (!_project || !items.count) return;
    NSString *path = nil;
    NSInteger minRow = NSIntegerMax, maxRow = -1;
    BOOL wholeFile = NO;
    for (NSPasteboardItem *item in items) {
        NSString *line = [item stringForType:NxLinePasteboardType];
        if (line.length) {
            NSRange r = [line rangeOfString:@"\n" options:NSBackwardsSearch];
            if (r.location != NSNotFound) {
                path = [line substringToIndex:r.location];
                NSInteger row = [[line substringFromIndex:r.location + 1] integerValue];
                minRow = std::min(minRow, row);
                maxRow = std::max(maxRow, row);
            }
        }
        NSString *f = [item stringForType:NxFilePasteboardType];
        if (f.length) { path = f; wholeFile = YES; }
    }
    if (!path.length) return;
    const nxedit::SourceFile *sf = _project->file_by_path(path.UTF8String);
    if (!sf) return;
    NSInteger a = wholeFile ? 1 : minRow + 1;
    NSInteger b = wholeFile ? (NSInteger)sf->lines.size() : maxRow + 1;
    if (a < 1) a = 1;
    if (b < a) return;

    NxEditorCell *c = [[NxEditorCell alloc] init];
    c.kind = NxCellOriginal;
    c.title = wholeFile ? [NSString stringWithFormat:@"元コード  %s (全体)", sf->path.c_str()]
                        : [NSString stringWithFormat:@"元コード  %s:%ld-%ld",
                           sf->path.c_str(), (long)a, (long)b];
    c.subtitle = @"ドラッグで追加したセル  Esc で削除";
    c.file = [NSString stringWithUTF8String:sf->path.c_str()];
    c.startLine = a;
    c.endLine = b;
    c.nodeIndex = -1;
    c.originalText = [NSString stringWithFormat:@"%s",
        _project->range_text(sf->path, (int)a, (int)b).c_str()];
    NxCellView *v = [self addCell:c atIndex:idx];
    [self scrollToCellView:v];
}

// ==================================================================
// バックパック (よく使うコード)
//
// 独立フレームに覚えて置き、ドラッグ (または Tab トグル) で
// 中央セルへ差し込む。中身は 1 行だけ (改行は持たない)。
// ==================================================================
- (NSString *)backpackPath {
    NSString *dir = [NSHomeDirectory() stringByAppendingPathComponent:@".neodax"];
    [[NSFileManager defaultManager] createDirectoryAtPath:dir
                              withIntermediateDirectories:YES
                                               attributes:nil
                                                    error:nil];
    return [dir stringByAppendingPathComponent:@"backpack.tsv"];
}

- (void)backpackReload {
    self.backpack = [NSMutableArray array];
    NSString *txt = [NSString stringWithContentsOfFile:[self backpackPath]
                                               encoding:NSUTF8StringEncoding error:nil];
    if (txt.length) {
        for (NSString *l in [txt componentsSeparatedByString:@"\n"]) {
            if (!l.length) continue;
            [self.backpack addObject:l];
        }
    }
    [self.backpackWindow reloadItems];
}

- (void)backpackSave {
    NSString *txt = [self.backpack componentsJoinedByString:@"\n"];
    [txt writeToFile:[self backpackPath] atomically:YES
            encoding:NSUTF8StringEncoding error:nil];
}

- (void)backpackAdd:(NSString *)s {
    if (!s.length) return;
    if (self.backpack.count && [self.backpack.firstObject isEqualToString:s]) return;
    [self.backpack insertObject:s atIndex:0];
    while ((NSInteger)self.backpack.count > NxBackpackMax) [self.backpack removeLastObject];
    [self backpackSave];
    [self.backpackWindow reloadItems];
}

/* 文字入力モードでドラッグ選択 → Enter で覚える。 */
- (void)storeSelectionFromTextView:(NxCodeTextView *)tv {
    NSRange sel = tv.selectedRange;
    if (sel.length == 0) return;
    NSString *s = [tv.string substringWithRange:sel];
    // 改行は持たない。1 スニペット = 1 行。
    s = [[s componentsSeparatedByString:@"\n"] componentsJoinedByString:@" "];
    s = NxTrim(s);
    if (!s.length) return;
    [self backpackAdd:s];
    self.status.stringValue = [NSString stringWithFormat:@"バックパックに覚える (%ld 件): %@",
                                (long)self.backpack.count, s];
}

/* 指定の位置にコードを 1 つ入れる。取り消しにも載る (insertText 経由)。 */
- (void)insertSnippet:(NSString *)s atIndex:(NSUInteger)i inTextView:(NxCodeTextView *)tv {
    if (!s.length || !tv) return;
    NSUInteger loc = (i > tv.string.length) ? tv.string.length : i;
    [tv insertText:s replacementRange:NSMakeRange(loc, 0)];
    tv.selectedRange = NSMakeRange(loc + s.length, 0);
    [tv.layoutManager ensureLayoutForTextContainer:tv.textContainer];
}

// ---- モード (shift 単押しで切替) ----
- (void)toggleBackpackMode {
    self.backpackMode = !self.backpackMode;
    if (!self.backpackMode) [self closePicker];
    [self updateModeStrip];
    self.status.stringValue = self.backpackMode
        ? @"クリックで置くモード (直前のコードを 1 クリックで挿入 / Tab でトグル)"
        : @"文字入力モード (選択 → Enter でバックパックに覚える)";
}

/* バックパックの独立フレームを出し入れする。 */
- (void)toggleBackpackWindow:(id)s {
    if (!self.backpackWindow) return;
    if (self.backpackWindow.isVisible) {
        [self.backpackWindow orderOut:nil];
    } else {
        if (!self.backpackWindow.parentWindow)
            [self.window addChildWindow:self.backpackWindow ordered:NSWindowAbove];
        [self.backpackWindow orderFront:nil];
    }
}

- (void)updateModeStrip {
    [self.modeStrip setNeedsDisplay:YES];
}

/* shift 単押し。浮いてる変換状態があれば、その確定を先にやる。 */
- (void)shiftTap {
    NSWindow *w = self.window.isKeyWindow ? self.window : NSApp.keyWindow;
    if (w && NxCommitIMEIfComposing(w)) return;
    [self toggleBackpackMode];
}

/* shift の単押し判定。どの窓にフォーカスがあっても同じ扱いにする。 */
- (BOOL)handleShiftEvent:(NSEvent *)event {
    if (event.type == NSEventTypeKeyDown) {
        if ((event.modifierFlags & NSEventModifierFlagShift) && event.keyCode != 56)
            self.shiftUsed = YES;
        return NO;
    }
    if (event.type == NSEventTypeFlagsChanged) {
        BOOL now = (event.modifierFlags & NSEventModifierFlagShift) != 0;
        if (now) {
            if (!self.shiftDown) { self.shiftDown = YES; self.shiftUsed = NO; }
        } else if (self.shiftDown) {
            self.shiftDown = NO;
            if (!self.shiftUsed) [self shiftTap];
        }
        return NO;
    }
    if (event.type == NSEventTypeKeyUp && event.keyCode == 56) {
        // flagsChanged が来なかった場合の保険。
        if (self.shiftDown) {
            self.shiftDown = NO;
            if (!self.shiftUsed) [self shiftTap];
        }
        return NO;
    }
    return NO;
}

// ---- Tab トグル (検索ボックスの下) ----
- (void)openPicker {
    if (!self.backpackMode) { NSBeep(); return; }
    if (!self.backpack.count) {
        NSBeep();
        self.status.stringValue = @"バックパックは空です (選択 → Enter で覚える)";
        return;
    }
    [self.picker showPicker];
    [self.picker.list reloadItems];
    [self.window makeFirstResponder:self.picker.field];
    [self.picker.field selectText:nil];
}

- (void)closePicker {
    if (!self.picker || self.picker.hidden) return;
    [self.picker hidePicker];
    if (self.activeCode) [self.window makeFirstResponder:self.activeCode];
}

/* 検索欄で Return (IME がなければ): 一覧へ。↑/↓ で選び、右で確定。 */
- (void)pickerSearchDone {
    [self.window makeFirstResponder:self.picker.list];
}

/* 一覧から検索欄へ戻る。 */
- (void)pickerSearchFocus {
    [self.window makeFirstResponder:self.picker.field];
    [self.picker.field selectText:nil];
}

/* 右矢印: 選んだコードを中央セルへ差し込む。 */
- (void)pickerConfirm {
    NSString *s = [self.picker.list selectedText];
    if (!s.length) { NSBeep(); return; }
    NxCodeTextView *tv = self.activeCode;
    if (!tv && self.stack.cellViews.count)
        tv = (NxCodeTextView *)self.stack.cellViews.firstObject.textView;
    if (tv) {
        [self insertSnippet:s atIndex:tv.selectedRange.location inTextView:tv];
        [self.window makeFirstResponder:tv];
    }
    self.lastExtracted = s;
    [self closePicker];
    self.status.stringValue = [NSString stringWithFormat:@"差し込み: %@", s];
}

- (void)pickerListMoved {
    NSString *s = [self.picker.list selectedText];
    self.status.stringValue = s.length ? [NSString stringWithFormat:@"選択: %@", s] : @"";
}

// 検索欄の 1 打ごとに絞り直す (上下キーはトグルに動かさない)。
- (void)controlTextDidChange:(NSNotification *)n {
    if (n.object == self.picker.field) {
        [self.picker.list reloadItems];
        return;
    }
}

/* 検索欄のコマンド。入力欄は field editor が受け取るので、
   ここ (デリゲート) で受ける。↑/↓ はトグルに動かさない。 */
- (BOOL)control:(NSControl *)c textView:(NSTextView *)tv doCommandBySelector:(SEL)sel {
    if (c != self.picker.field) return NO;
    if (sel == @selector(insertNewline:)) {
        // 変換中なら IME に任せる。変換前のひらがなを入れない。
        if ([tv hasMarkedText]) return YES;
        [self pickerSearchDone];       // 一覧へ (↑/↓ で選び、右で確定)
        return YES;
    }
    if (sel == @selector(insertTab:)) {
        [self pickerSearchDone];
        return YES;
    }
    if (sel == @selector(cancelOperation:)) {
        [self closePicker];
        return YES;
    }
    if (sel == @selector(moveUp:) || sel == @selector(moveDown:)) {
        return YES;                     // 検索入力に任せる (トグルは動かさない)
    }
    return NO;
}

- (void)saveAll {
    if (!_project) return;
    NSMutableDictionary<NSString *, NSMutableArray<NSDictionary *> *> *byFile =
        [NSMutableDictionary dictionary];
    for (NxEditorCell *c in self.cells) {
        if (c.kind == NxCellOriginal) continue;
        if (!c.file.length || c.endLine < c.startLine) continue;
        NxCellView *v = nil;
        for (NxCellView *x in self.stack.cellViews)
            if (x.cell == c) { v = x; break; }
        if (!v) continue;
        NSString *text = v.textView.string;
        if ([text isEqualToString:c.originalText ?: @""]) continue;
        if (NxTrim(text).length == 0) continue;
        NSMutableArray *arr = byFile[c.file];
        if (!arr) { arr = [NSMutableArray array]; byFile[c.file] = arr; }
        [arr addObject:@{@"cell": c, @"start": @(c.startLine),
                         @"end": @(c.endLine), @"text": text}];
    }

    NSInteger saved = 0;
    NSMutableString *errors = [NSMutableString string];
    for (NSString *file in byFile) {
        NSMutableArray *arr = byFile[file];
        [arr sortUsingComparator:^NSComparisonResult(NSDictionary *a, NSDictionary *b) {
            return [b[@"start"] compare:a[@"start"]];
        }];
        NSInteger lastStart = NSIntegerMax;
        for (NSDictionary *d in arr) {
            NSInteger a = [d[@"start"] integerValue];
            NSInteger b = [d[@"end"] integerValue];
            NSString *text = d[@"text"];
            if (b >= lastStart) {
                [errors appendFormat:@"重なりをスキップ: %@:%ld-%ld\n", file, (long)a, (long)b];
                continue;
            }
            std::string err;
            if (!_project->replace_lines(file.UTF8String, (int)a, (int)b,
                                         text.UTF8String, err)) {
                [errors appendFormat:@"%s\n", err.c_str()];
                continue;
            }
            NSInteger newLines = NxLineCount(text);
            NSInteger delta = newLines - (b - a + 1);
            NxEditorCell *c = d[@"cell"];
            c.originalText = text;
            c.endLine = a + newLines - 1;
            for (NxEditorCell *other in self.cells) {
                if (other == c || ![other.file isEqualToString:file]) continue;
                if (other.startLine > b) {
                    other.startLine += delta;
                    other.endLine += delta;
                }
            }
            lastStart = a;
            saved++;
        }
        std::string err;
        if (!_project->write_file(file.UTF8String, err))
            [errors appendFormat:@"%s\n", err.c_str()];
    }
    [self showFileId:self.currentFileId line:1];
    self.status.stringValue = [NSString stringWithFormat:@"保存: %ld セル%@",
        (long)saved, errors.length ? [NSString stringWithFormat:@" / %@", errors] : @""];
}

@end

// ==================================================================
// main
// ==================================================================
static void build_menu(NxEditorController *ctl) {
    NSMenu *bar = [[NSMenu alloc] init];
    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    [bar addItem:appItem];
    NSMenu *appMenu = [[NSMenu alloc] init];
    [appMenu addItemWithTitle:@"フォルダを開く…" action:@selector(openFolderAction:) keyEquivalent:@"o"].target = ctl;
    [appMenu addItemWithTitle:@"保存" action:@selector(saveAllAction:) keyEquivalent:@"s"].target = ctl;
    [appMenu addItemWithTitle:@"バックパックの表示 / 隠す" action:@selector(toggleBackpackWindow:) keyEquivalent:@"b"].target = ctl;
    [appMenu addItemWithTitle:@"従来の NeoDAX" action:@selector(launchLegacy:) keyEquivalent:@"N"].target = ctl;
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:@"終了" action:@selector(terminate:) keyEquivalent:@"q"].target = NSApp;
    appItem.submenu = appMenu;

    NSMenuItem *winItem = [[NSMenuItem alloc] init];
    [bar addItem:winItem];
    NSMenu *winMenu = [[NSMenu alloc] initWithTitle:@"ウィンドウ"];
    [winMenu addItemWithTitle:@"閉じる" action:@selector(performClose:) keyEquivalent:@"w"].target = nil;
    winItem.submenu = winMenu;
    NSApp.mainMenu = bar;
}

int main(int argc, char **argv) {
    @autoreleasepool {
        NSString *root = nil, *map = nil;
        for (int i = 1; i < argc; i++) {
            if (!std::strcmp(argv[i], "--map") && i + 1 < argc) map = [NSString stringWithUTF8String:argv[++i]];
            else if (argv[i][0] != '-') root = [NSString stringWithUTF8String:argv[i]];
        }
        if (!root) root = [[NSFileManager defaultManager] currentDirectoryPath];

        // Finder 起動でも reviewer を見つけられるように、実行ファイルから
        // リポジトリ根を探して cwd を合わせる。見つからなければ現状維持。
        NSFileManager *fm = [NSFileManager defaultManager];
        NSString *exeDir = [[[NSBundle mainBundle] executablePath] stringByDeletingLastPathComponent];
        NSString *resReviewer = [exeDir stringByAppendingPathComponent:
            @"../Resources/java-review/neodax-java-review"];
        if ([fm fileExistsAtPath:resReviewer])
            setenv("NX_JAVA_REVIEW", resReviewer.UTF8String, 1);
        if (![fm fileExistsAtPath:@"tools/java-review/neodax-java-review"]) {
            NSString *d = [[[NSBundle mainBundle] executablePath] stringByDeletingLastPathComponent];
            for (int i = 0; i < 6 && d.length > 1; i++) {
                NSString *probe = [d stringByAppendingPathComponent:@"tools/java-review/neodax-java-review"];
                if ([fm fileExistsAtPath:probe]) { chdir(d.UTF8String); break; }
                d = [d stringByDeletingLastPathComponent];
            }
        }

        NxEditorController *ctl = [[NxEditorController alloc] init];
        ctl.rootPath = root;
        ctl.mapPath = map;

        NSApplication *app = [NSApplication sharedApplication];
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        build_menu(ctl);
        app.delegate = ctl;
        [app run];
    }
    return 0;
}
