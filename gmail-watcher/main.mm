// main.mm — Gmail 新着ビューア (macOS, Cocoa/Objective-C++)
// ウィンドウがキー (フォーカス) を得た時点で、Safari の Gmail タブから
// 未読一覧を観測して表示する。各行の「削除」ボタンで Gmail 上の Trash へ移動。
#import <Cocoa/Cocoa.h>

#include <cstdio>
#include <string>
#include <vector>
#include <array>

std::vector<std::array<std::string,3>> gmailFetchUnread(bool *ok, std::string *err);
void gmailDeleteUnread(int index, bool *ok, std::string *msg);

static NSString *toNS(const std::string &s) {
    return [NSString stringWithUTF8String:s.c_str()] ?: @"";
}

@interface AppDelegate : NSObject <NSApplicationDelegate, NSWindowDelegate, NSTableViewDataSource, NSTableViewDelegate>
@property (strong) NSWindow *window;
@property (strong) NSTableView *table;
@property (strong) NSTextField *status;
@property (copy) NSMutableArray<NSDictionary *> *rows; // from/subject/snippet
@property (atomic) BOOL refreshing;
@end

@implementation AppDelegate

- (void)applicationDidFinishLaunching:(NSNotification *)note {
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    self.rows = [NSMutableArray array];

    NSRect frame = NSMakeRect(0, 0, 760, 460);
    NSUInteger style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                       NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable;
    self.window = [[NSWindow alloc] initWithContentRect:frame
                                              styleMask:style
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    self.window.title = @"Gmail 新着 (Safari 観測)";
    self.window.delegate = self;
    [self.window center];

    NSTableColumn *cFrom   = [[NSTableColumn alloc] initWithIdentifier:@"from"];
    cFrom.title = @"差出人";       cFrom.width = 170;
    NSTableColumn *cSubj   = [[NSTableColumn alloc] initWithIdentifier:@"subject"];
    cSubj.title = @"件名";         cSubj.width = 200;
    NSTableColumn *cSnip   = [[NSTableColumn alloc] initWithIdentifier:@"snippet"];
    cSnip.title = @"先頭行";       cSnip.width = 240;
    NSTableColumn *cDel    = [[NSTableColumn alloc] initWithIdentifier:@"del"];
    cDel.title = @"";              cDel.width = 80; cDel.resizingMask = NSTableColumnNoResizing;

    self.table = [[NSTableView alloc] init];
    for (NSTableColumn *c in @[cFrom, cSubj, cSnip, cDel])
        [self.table addTableColumn:c];
    self.table.dataSource = self;
    self.table.delegate = self;
    self.table.rowHeight = 26;
    self.table.allowsColumnReordering = NO;

    NSScrollView *sv = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 30, 760, 400)];
    sv.documentView = self.table;
    sv.hasVerticalScroller = YES;
    sv.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

    NSButton *refresh = [NSButton buttonWithTitle:@"更新" target:self action:@selector(refresh:)];
    refresh.frame = NSMakeRect(10, 4, 70, 24);
    refresh.bezelStyle = NSBezelStyleRounded;

    self.status = [NSTextField labelWithString:@""];
    self.status.frame = NSMakeRect(90, 8, 650, 18);
    self.status.autoresizingMask = NSViewWidthSizable;
    self.status.lineBreakMode = NSLineBreakByTruncatingTail;

    self.window.contentView = [[NSView alloc] initWithFrame:frame];
    [self.window.contentView addSubview:sv];
    [self.window.contentView addSubview:refresh];
    [self.window.contentView addSubview:self.status];

    [self.window makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    [self refresh:nil];
}

// 表示タイミング: ウィンドウへフォーカスが当たったとき (クリックでキー化されたときもこれが発火)。
- (void)windowDidBecomeKey:(NSNotification *)note {
    [self refresh:nil];
}

- (IBAction)refresh:(id)sender {
    if (self.refreshing) return;
    self.refreshing = YES;
    self.status.stringValue = @"Safari の Gmail タブを観測中...";
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        bool ok = false; std::string err;
        auto unread = gmailFetchUnread(&ok, &err);
        dispatch_async(dispatch_get_main_queue(), ^{
            [self.rows removeAllObjects];
            if (!ok) {
                self.status.stringValue = toNS(err);
            } else if (unread.empty()) {
                self.status.stringValue = @"新着 (未読) はありません。Gmail にログインしているか、既読にないか確認してください。";
            } else {
                for (auto &f : unread)
                    [self.rows addObject:@{ @"from": toNS(f[0]),
                                            @"subject": toNS(f[1]),
                                            @"snippet": toNS(f[2]) }];
                self.status.stringValue = [NSString stringWithFormat:@"%ld 件の新着", (long)unread.size()];
            }
            [self.table reloadData];
            self.refreshing = NO;
        });
    });
}

- (IBAction)deleteClicked:(NSButton *)btn {
    NSInteger row = btn.tag;
    if (row < 0 || row >= (NSInteger)self.rows.count) return;
    self.status.stringValue = @"削除中...";
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        bool ok = false; std::string msg;
        gmailDeleteUnread((int)row, &ok, &msg);
        dispatch_async(dispatch_get_main_queue(), ^{
            self.status.stringValue = toNS(msg);
            [self refresh:nil];
        });
    });
}

#pragma mark NSTableView

- (NSInteger)numberOfRowsInTableView:(NSTableView *)tv { return self.rows.count; }

- (NSView *)tableView:(NSTableView *)tv viewForTableColumn:(NSTableColumn *)col row:(NSInteger)row {
    NSDictionary *d = self.rows[row];
    if ([col.identifier isEqual:@"del"]) {
        NSButton *b = [NSButton buttonWithTitle:@"削除" target:self action:@selector(deleteClicked:)];
        b.tag = row;
        b.bezelStyle = NSBezelStyleRounded;
        return b;
    }
    NSTableCellView *v = [[NSTableCellView alloc] init];
    NSTextField *t = [NSTextField wrappingLabelWithString:@""];
    t.lineBreakMode = NSLineBreakByTruncatingTail;
    t.translatesAutoresizingMaskIntoConstraints = NO;
    if ([col.identifier isEqual:@"from"])    t.stringValue = d[@"from"];
    if ([col.identifier isEqual:@"subject"]) t.stringValue = d[@"subject"];
    if ([col.identifier isEqual:@"snippet"]) t.stringValue = d[@"snippet"];
    [v addSubview:t];
    [NSLayoutConstraint activateConstraints:@[
        [t.leadingAnchor constraintEqualToAnchor:v.leadingAnchor constant:2],
        [t.trailingAnchor constraintEqualToAnchor:v.trailingAnchor constant:-2],
        [t.centerYAnchor constraintEqualToAnchor:v.centerYAnchor],
    ]];
    return v;
}

@end

int main(int argc, const char **argv) {
    @autoreleasepool {
        // 観測モード: 未読一覧を TSV (1 行 3 列 <kind>\t<key>\t<value>) で出す。
        // splice の Node に渡す観測データ (data 行) を作るだけ。状態は持たない。
        if (argc > 1 && std::string(argv[1]) == "--once") {
            bool ok = false; std::string err;
            auto unread = gmailFetchUnread(&ok, &err);
            if (!ok) { std::fprintf(stderr, "%s\n", err.c_str()); return 1; }
            std::printf("rows\tcount\t%zu\n", unread.size());
            for (size_t i = 0; i < unread.size(); i++)
                std::printf("row\t%zu\t%s | %s | %s\n",
                            i, unread[i][0].c_str(), unread[i][1].c_str(), unread[i][2].c_str());
            return 0;
        }
        AppDelegate *del = [AppDelegate new];
        [NSApplication sharedApplication];
        [NSApp setDelegate:del];
        [NSApp run];
    }
    return 0;
}
