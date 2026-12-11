# Builds the SDD card runner and every card, detects the environment and runs
# the cards, which measure the codebase and score its health.
#
#   make            compile card_runner and cards/*.cpp
#   make facts      write facts/detected.facts from the real environment
#   make run        compile, detect facts, run all cards (non-zero exit on failure);
#                   results and scores are also written to results.json (sdd-record stores them)
#   make baseline   run, then write the measured scores into the facts files as baselines
#   make run FACTS=facts/other.facts   use a hand-written environment facts file
#   make clean
#
# Cards are C++ only; card_runner runs only compiled cards, so always build with make.

CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O1 -Wall -Wextra

CARD_SOURCES  := $(wildcard cards/*.cpp)
CARD_BINARIES := $(CARD_SOURCES:.cpp=)
CARD_HEADERS  := $(wildcard cards/*.h)
FACTS ?= facts/detected.facts

all: card_runner $(CARD_BINARIES)

card_runner: card_runner.cpp
	$(CXX) $(CXXFLAGS) $< -o $@

cards/%: cards/%.cpp $(CARD_HEADERS)
	$(CXX) $(CXXFLAGS) $< -o $@

facts:
	./detect_facts.sh > facts/detected.facts.tmp && mv facts/detected.facts.tmp facts/detected.facts
	@cat facts/detected.facts

run: all
	@if [ "$(FACTS)" = "facts/detected.facts" ]; then $(MAKE) --no-print-directory facts; fi
	./card_runner $(FACTS) --json results.json

baseline: all
	@if [ "$(FACTS)" = "facts/detected.facts" ]; then $(MAKE) --no-print-directory facts; fi
	./card_runner $(FACTS) --json results.json --baseline

clean:
	rm -f card_runner $(CARD_BINARIES) facts/detected.facts results.json

.PHONY: all facts run baseline clean
