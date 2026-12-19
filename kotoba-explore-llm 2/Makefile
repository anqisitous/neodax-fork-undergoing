# kotoba-explore-llm — ビルド
#
# 必要条件:
#   - c++ (C++17)
#   - macOS Foundation (自前ブラウザ部品 browser.mm: NSURLSession で取得。
#     Safari / WebKit は使わない。curl はもう使わない)
#   - dig  (webfetch の DNS ウォーク: AXFR / NSEC / A レコード確認)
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
LDFLAGS ?= -framework Foundation

all: essay think kotoba_demo webfetch loop logscan jump

essay: essay.cpp
	$(CXX) $(CXXFLAGS) essay.cpp -o essay

think: think.cpp
	$(CXX) $(CXXFLAGS) think.cpp -o think

kotoba_demo: kotoba_demo.cpp
	$(CXX) $(CXXFLAGS) kotoba_demo.cpp -o kotoba_demo

browser.o: browser.mm
	$(CXX) $(OBJCFLAGS) -c browser.mm -o browser.o

webfetch: webfetch.cpp browser.o
	$(CXX) $(CXXFLAGS) webfetch.cpp browser.o $(LDFLAGS) -o webfetch

loop: loop.cpp
	$(CXX) $(CXXFLAGS) loop.cpp -o loop

# jump: 実例 HTML のジャンプ率 + 操作シミュレーション (依存は hexio.hpp のみ。macOS 不要)
jump: jump.cpp hexio.hpp
	$(CXX) $(CXXFLAGS) jump.cpp -o jump

logscan: logscan.cpp
	$(CXX) $(CXXFLAGS) logscan.cpp -o logscan

# 自律の巡: loop_plan.txt に版を書いてから: make loop && ./loop
# 調べたい語を queries.tsv に書いてから: make webfetch && make essay
.PHONY: all
