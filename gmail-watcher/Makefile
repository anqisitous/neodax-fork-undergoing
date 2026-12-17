# Gmail 新着ビューア — macOS ネイティブ (Objective-C++)
# 依存: 標準の Cocoa フレームワークのみ。外部ライブラリ不要。
CXX      = clang++
CXXFLAGS = -std=c++17 -Wall -O2
FRAMEWORKS = -framework Cocoa

TARGET = gmail-watcher
VERIFY = verify-splice
OBJS   = main.mm gmail_scrape.mm

all: $(TARGET) $(VERIFY)

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) $(FRAMEWORKS) -o $@ $(OBJS)

# splice 流検査器 (Node → emit → bake → run)。外部依存なし
$(VERIFY): verify_splice.mm
	$(CXX) $(CXXFLAGS) -o $@ verify_splice.mm

clean:
	rm -f $(TARGET) $(VERIFY)

.PHONY: all clean
