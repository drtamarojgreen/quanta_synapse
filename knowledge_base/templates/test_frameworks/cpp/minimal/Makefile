# Build and run the tests with g++ and make only.
#
#   make test        build and run all tests (non-zero exit on failure)
#   make test ARGS=divide   run tests whose name contains "divide"
#   make coverage    run with gcov instrumentation and print line coverage

CXX      ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Wpedantic -g
BUILD    := build

SRCS       := $(wildcard src/*.cpp)
TEST_SRCS  := $(wildcard tests/*.cpp)

$(BUILD)/tests: $(SRCS) $(TEST_SRCS) $(wildcard src/*.h) tests/test_framework.h
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -Isrc -Itests $(SRCS) $(TEST_SRCS) -o $@

test: $(BUILD)/tests
	./$(BUILD)/tests $(ARGS)

# Each source is compiled to its own object so gcov finds <name>.gcno/.gcda
# (compiling and linking in one command names them <binary>-<name>.gcda).
coverage:
	rm -rf $(BUILD)/coverage
	mkdir -p $(BUILD)/coverage
	cd $(BUILD)/coverage && \
	  for f in $(SRCS) $(TEST_SRCS); do \
	    $(CXX) $(CXXFLAGS) --coverage -O0 -I../../src -I../../tests -c ../../$$f || exit 1; \
	  done && \
	  $(CXX) --coverage *.o -o tests && ./tests && \
	  gcov -o . $(addprefix ../../,$(SRCS)) | grep -A1 "^File '../../src/"

clean:
	rm -rf $(BUILD)

.PHONY: test coverage clean
