ROOT := ../..
BUILD := $(ROOT)/build
CXX ?= clang++
CXXFLAGS ?= -std=c++20 -O2 -g -Wall -Wextra -Wpedantic -Werror -pthread
INCLUDES := -Iinclude

CORE_SRCS := src/book.cpp src/exchange.cpp
SERVER_SRCS := src/protocol.cpp src/server.cpp src/main.cpp

.PHONY: all test test-sanitize test-tsan

all: $(BUILD)/cpp-engine $(BUILD)/cpp-conformance

$(BUILD)/cpp-engine: $(SERVER_SRCS) $(CORE_SRCS) $(wildcard include/matching/*.hpp) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(INCLUDES) $(SERVER_SRCS) $(CORE_SRCS) -o $@

$(BUILD)/cpp-conformance: src/conformance_main.cpp $(CORE_SRCS) $(wildcard include/matching/*.hpp) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(INCLUDES) src/conformance_main.cpp $(CORE_SRCS) -o $@

test: $(BUILD)/cpp-tests
	$(BUILD)/cpp-tests

$(BUILD)/cpp-tests: tests/book_test.cpp $(CORE_SRCS) $(wildcard include/matching/*.hpp) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(INCLUDES) tests/book_test.cpp $(CORE_SRCS) -o $@

test-sanitize: $(BUILD)/cpp-tests-asan
	$(BUILD)/cpp-tests-asan

$(BUILD)/cpp-tests-asan: tests/book_test.cpp $(CORE_SRCS) $(wildcard include/matching/*.hpp) | $(BUILD)
	$(CXX) $(CXXFLAGS) -fsanitize=address,undefined -fno-omit-frame-pointer $(INCLUDES) tests/book_test.cpp $(CORE_SRCS) -o $@

test-tsan: $(BUILD)/cpp-tests-tsan
	$(BUILD)/cpp-tests-tsan

$(BUILD)/cpp-tests-tsan: tests/book_test.cpp $(CORE_SRCS) $(wildcard include/matching/*.hpp) | $(BUILD)
	$(CXX) $(CXXFLAGS) -fsanitize=thread -fno-omit-frame-pointer $(INCLUDES) tests/book_test.cpp $(CORE_SRCS) -o $@

$(BUILD):
	@mkdir -p $@
