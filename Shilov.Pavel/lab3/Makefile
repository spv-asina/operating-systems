CXX ?= g++
CXXFLAGS = -std=c++17 -Wall -Wextra -Werror -O2 -pthread
.PHONY: all test clean
all: benchmark
benchmark: main.cpp structures.hpp
	$(CXX) $(CXXFLAGS) main.cpp -o benchmark
test: benchmark
	./benchmark --items 10000 --repeats 3
clean:
	rm -f benchmark
