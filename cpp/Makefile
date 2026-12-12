# Builds the knowledge base C++ interface (static library, including the
# QuantaSynapse connector and KnowledgeBaseConnector), its CLI and tests.
#
#   make            -> build/libquanta_kb.a, build/kb_cli, build/kb_review, build/test_knowledge_base
#   make test       -> run unit tests (integration tests need QS_KB_TEST_PORT;
#                      see scripts/test_knowledge_base.sh)
#   make clean
#
# Link your own code with:  -Icpp/include cpp/build/libquanta_kb.a -pthread

CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS += -Iinclude
AR       ?= ar

BUILD := build
LIB   := $(BUILD)/libquanta_kb.a
SRCS  := src/knowledge_base/Json.cpp src/knowledge_base/Schema.cpp \
         src/knowledge_base/TissDBClient.cpp src/knowledge_base/KnowledgeBase.cpp \
         src/knowledge_base/Connector.cpp src/knowledge_base/Review.cpp \
         src/knowledge_base/ReviewConfig.cpp src/knowledge_base/ReviewEditor.cpp \
         src/knowledge_base/ReviewApp.cpp src/knowledge_base/ReviewControls.cpp \
         src/knowledge_base/ReviewViews.cpp src/QuantaSynapse.cpp
LDLIBS += -pthread
OBJS  := $(SRCS:%.cpp=$(BUILD)/%.o)
DEPS  := $(OBJS:.o=.d) $(BUILD)/tools/kb_cli.d $(BUILD)/tools/kb_review.d $(BUILD)/tests/test_knowledge_base.d

all: $(LIB) $(BUILD)/kb_cli $(BUILD)/kb_review $(BUILD)/test_knowledge_base

$(BUILD)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(LIB): $(OBJS)
	$(AR) rcs $@ $^

$(BUILD)/kb_cli: $(BUILD)/tools/kb_cli.o $(LIB)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/kb_review: $(BUILD)/tools/kb_review.o $(LIB)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/test_knowledge_base: $(BUILD)/tests/test_knowledge_base.o $(LIB)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LDLIBS)

test: $(BUILD)/test_knowledge_base
	./$(BUILD)/test_knowledge_base

clean:
	rm -rf $(BUILD)

.PHONY: all test clean
-include $(DEPS)
