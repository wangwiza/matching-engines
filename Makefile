ROOT := $(CURDIR)
BUILD := $(ROOT)/build
CXX ?= g++
CXXFLAGS ?= -std=c++20 -O2 -g -Wall -Wextra -Wpedantic -Werror -pthread
SERVER_CPUS ?= 0-7
CLIENT_CPUS ?= 8-11

.PHONY: all build cpp go bench-binaries test test-cpp test-go test-conformance \
        test-protocol test-benchmark smoke publish clean

all: build

$(BUILD):
	mkdir -p $(BUILD)

build: cpp go $(BUILD)/bench-driver $(BUILD)/cpp-corebench

cpp: | $(BUILD)
	$(MAKE) -C engines/cpp CXX="$(CXX)" all

go: | $(BUILD)
	cd engines/go && go build -o $(BUILD)/go-engine ./cmd/engine
	cd engines/go && go build -o $(BUILD)/go-conformance ./cmd/conformance
	cd engines/go && go build -o $(BUILD)/go-corebench ./cmd/corebench

$(BUILD)/bench-driver: bench/driver.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) bench/driver.cpp -o $@

$(BUILD)/cpp-corebench: bench/corebench_cpp.cpp engines/cpp/src/book.cpp \
                         engines/cpp/include/matching/book.hpp \
                         engines/cpp/include/matching/types.hpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -Iengines/cpp/include bench/corebench_cpp.cpp \
		engines/cpp/src/book.cpp -o $@

test: test-cpp test-go test-conformance test-protocol test-benchmark

test-cpp:
	$(MAKE) -C engines/cpp CXX="$(CXX)" test test-sanitize test-tsan

test-go:
	cd engines/go && go test ./...
	cd engines/go && go test -race ./...

test-conformance: build
	python3 tests/conformance_test.py

test-protocol: build
	python3 tests/protocol_test.py $(BUILD)/cpp-engine $(BUILD)/go-engine

test-benchmark: build
	python3 tests/benchmark_test.py

smoke: build
	python3 bench/run.py --results-dir bench/results/tmp/smoke \
		--server-cpus $(SERVER_CPUS) --client-cpus $(CLIENT_CPUS) \
		--clients 1,2 --trials 2 --noop-trials 1 --core-trials 1 \
		--ops 2000 --warmup 200 --core-ops 20000
	python3 bench/analyze.py --results-dir bench/results/tmp/smoke

publish: build
	python3 bench/run.py --server-cpus $(SERVER_CPUS) --client-cpus $(CLIENT_CPUS)
	python3 bench/analyze.py

clean:
	rm -rf $(BUILD)
