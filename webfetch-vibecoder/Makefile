# webfetch-vibecoder — ビルド
#
# 必要条件:
#   - c++ (C++17)
#   - curl (webfetch が popen で呼ぶ。**他に依存なし** — browser.mm や
#     kotoba 側の部品は使わない)
#
# 流れ (1 本道。各段は TSV で受け渡す):
#   vibecoder <要件ファイル>
#     → terms.tsv / queries.tsv
#     → webfetch (queries.tsv → context.tsv)
#     → llm <要件ファイル>   (context.tsv があれば文脈に足して学習)
#       → model.tsv / draft.txt / run.tsv
#
# API キーは不要 (取得は curl、生成は n-gram の自前モデル)。

CXX ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra

all: vibecoder webfetch llm

vibecoder: vibecoder.cpp
	$(CXX) $(CXXFLAGS) vibecoder.cpp -o vibecoder

webfetch: webfetch.cpp
	$(CXX) $(CXXFLAGS) webfetch.cpp -o webfetch

llm: llm.cpp
	$(CXX) $(CXXFLAGS) llm.cpp -o llm

# 調べたい語を queries.tsv に書いてから: make webfetch && ./llm <要件ファイル>
.PHONY: all
