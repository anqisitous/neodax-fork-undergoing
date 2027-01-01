CXX ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra
OUT := process_observe

all: $(OUT)

$(OUT): process_observe.cpp
	$(CXX) $(CXXFLAGS) $< -o $@

check:
	$(CXX) $(CXXFLAGS) -Werror -fsyntax-only process_observe.cpp

clean:
	rm -f $(OUT)

.PHONY: all check clean
