ROOT := ../..
BUILD := $(ROOT)/build
CXX ?= clang++
CXXFLAGS ?= -std=c++20 -O2 -g -Wall -Wextra -Wpedantic -Werror -pthread
INCLUDES := -Iinclude

CORE_SRCS := src/book.cpp src/exchange.cpp

.PHONY: test test-sanitize test-tsan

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
