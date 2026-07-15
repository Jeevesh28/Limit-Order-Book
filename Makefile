CXX      ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic -pthread -Iinclude
LDFLAGS  ?= -pthread

CORE   := src/order_book.cpp src/matching_engine.cpp src/snapshot.cpp src/protocol.cpp
SERVER := $(CORE) src/exchange.cpp src/tcp_server.cpp src/main.cpp
TESTS  := $(CORE) src/exchange.cpp tests/unit_tests.cpp

.PHONY: all test load clean

all: build/engine build/unit_tests

build/engine: $(SERVER) $(wildcard include/*.h) | build
	$(CXX) $(CXXFLAGS) -o $@ $(SERVER) $(LDFLAGS)

build/unit_tests: $(TESTS) $(wildcard include/*.h) | build
	$(CXX) $(CXXFLAGS) -o $@ $(TESTS) $(LDFLAGS)

build:
	mkdir -p build

test: build/unit_tests
	./build/unit_tests

# Start ./build/engine in another terminal first.
load:
	python3 tests/load_test.py --orders 1000

clean:
	rm -rf build book.snap book.snap.tmp trades.log
