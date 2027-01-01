CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra

UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Darwin)
PDF_ANALYZER_SOURCE = pdf_analyzer.mm
PDF_ANALYZER_FLAGS = -x objective-c++ -fobjc-arc
else
PDF_ANALYZER_SOURCE = pdf_analyzer.cpp
PDF_ANALYZER_FLAGS =
endif

all: workflow_audit pdf_analyzer.o

workflow_audit: workflow_audit.cpp
	$(CXX) $(CXXFLAGS) workflow_audit.cpp -o workflow_audit

pdf_analyzer.o: $(PDF_ANALYZER_SOURCE) pdf_analyzer.hpp
	$(CXX) $(CXXFLAGS) $(PDF_ANALYZER_FLAGS) -c $(PDF_ANALYZER_SOURCE) -o $@

clean:
	rm -f workflow_audit pdf_analyzer.o

.PHONY: all clean
