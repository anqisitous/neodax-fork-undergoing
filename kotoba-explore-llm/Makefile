# kotoba-explore-llm — ビルド
#
# 必要条件:
#   - c++ (C++17)
#   - macOS AppKit / WebKit (非表示 WKWebView で HTML を開き JavaScript を実行)
#
# webfetch は「調べたい語 → 取得した文脈」をデータとして落とす取得器。
#   queries.rest  (SEARCH <語>、任意で GET <URL>、### で 1 件を閉じる)
#     → webfetch が自前ブラウザ (browser.mm) で取得
#     → context.hex (括弧階層、hex 葉: 語 → URL → タイトル/本文)
#     → page_records/*.rest (URL/title/body を 1 ページごとに保存、lookup 対象)
#       → essay.cpp / think.cpp が文脈データとして読む (あれば使う, なくても動く)
#
# API キーは不要 (web 取得は browser.mm のみ)。キーを平文保存する箇所はない。

CXX ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra
OBJCFLAGS ?= -x objective-c++ -std=c++17 -O2 -Wall -Wextra
LDFLAGS ?= -framework Foundation -framework AppKit -framework WebKit

all: essay think mend kotoba_demo webfetch loop logscan native-tools morph.o logic.o

# Python の read_cookie.py / fetcher.py を置き換える native 入口。
# neodax の web 分類ライブラリを再利用し、curl_cffi を使わない。
NATIVE_WEB_LIBS = ../src/lib/libnxc_web.a ../src/lib/libnxc_core.a
NATIVE_WEB_FLAGS = -I../src $(LDFLAGS) -framework Security -lsqlite3 -lpthread

../src/lib/libnxc_web.a ../src/lib/libnxc_core.a:
	$(MAKE) -C ../src nx-categories

native-tools: read_cookie fetcher

read_cookie: read_cookie.cpp $(NATIVE_WEB_LIBS)
	$(CXX) $(CXXFLAGS) -I../src read_cookie.cpp $(NATIVE_WEB_LIBS) $(NATIVE_WEB_FLAGS) -o read_cookie

fetcher: fetcher.cpp fetcher.hpp $(NATIVE_WEB_LIBS)
	$(CXX) $(CXXFLAGS) -DNX_FETCHER_CLI -I../src fetcher.cpp $(NATIVE_WEB_LIBS) $(NATIVE_WEB_FLAGS) -o fetcher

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

webfetch: webfetch.cpp browser.o $(NATIVE_WEB_LIBS)
	$(CXX) $(CXXFLAGS) -I../src webfetch.cpp browser.o $(NATIVE_WEB_LIBS) $(NATIVE_WEB_FLAGS) -o webfetch

loop: loop.cpp
	$(CXX) $(CXXFLAGS) loop.cpp -o loop

logscan: logscan.cpp
	$(CXX) $(CXXFLAGS) logscan.cpp -o logscan

morph.o: morph.cpp morph.hpp
	$(CXX) $(CXXFLAGS) -c morph.cpp -o morph.o

logic.o: logic.cpp logic.hpp
	$(CXX) $(CXXFLAGS) -c logic.cpp -o logic.o

# 自律の巡: loop_plan.txt に版を書いてから: make loop && ./loop
# 調べたい語を queries.rest に書いてから: make webfetch && make essay
# 修繕の巡: make mend && ./mend && ./think
.PHONY: all native-tools
