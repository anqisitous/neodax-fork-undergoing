# kotoba-explore-llm — ビルド
#
# 必要条件:
#   - c++ (C++17)
#   - macOS AppKit / WebKit (非表示 WKWebView で HTML を開き JavaScript を実行)
#
# webfetch は「調べたい語 → 取得した文脈」をデータとして落とす取得器。
#   queries.tsv  (1 行 1 語, 任意で 2 列目に URL)
#     → webfetch が自前ブラウザ (browser.mm) で取得
#     → context.tsv (1 行 4 列: 語 \t 出典URL \t 文脈 \t 選択理由)
#       → essay.cpp / think.cpp が文脈データとして読む (あれば使う, なくても動く)
#
# API キーは不要 (web 取得は browser.mm のみ)。キーを平文保存する箇所はない。

CXX ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra
OBJCFLAGS ?= -x objective-c++ -std=c++17 -O2 -Wall -Wextra
LDFLAGS ?= -framework Foundation -framework AppKit -framework WebKit

all: essay think mend kotoba_demo webfetch loop logscan

essay: essay.cpp essay_categories.hpp chain_layers.hpp kotoba_ring.hpp
	$(CXX) $(CXXFLAGS) -I../src/integration/plan essay.cpp -o essay

mend: mend.cpp
	$(CXX) $(CXXFLAGS) mend.cpp -o mend

think: think.cpp essay_categories.hpp chain_layers.hpp
	$(CXX) $(CXXFLAGS) think.cpp -o think

kotoba_demo: kotoba_demo.cpp
	$(CXX) $(CXXFLAGS) kotoba_demo.cpp -o kotoba_demo

browser.o: browser.mm
	$(CXX) $(OBJCFLAGS) -c browser.mm -o browser.o

webfetch: webfetch.cpp browser.o
	$(CXX) $(CXXFLAGS) webfetch.cpp browser.o $(LDFLAGS) -o webfetch

loop: loop.cpp
	$(CXX) $(CXXFLAGS) loop.cpp -o loop

logscan: logscan.cpp
	$(CXX) $(CXXFLAGS) logscan.cpp -o logscan

# 自律の巡: loop_plan.txt に版を書いてから: make loop && ./loop
# 調べたい語を queries.tsv に書いてから: make webfetch && make essay
# 修繕の巡: make mend && ./mend && ./think
.PHONY: all
