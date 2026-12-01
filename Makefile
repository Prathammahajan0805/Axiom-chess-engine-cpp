CXX ?= g++
CXXFLAGS ?= -O3 -std=c++17
SRC = $(filter-out bitboards/generateMagic_numbers.cpp,$(wildcard bitboards/*.cpp))

chess: $(SRC) $(wildcard bitboards/*.h bitboards/*.hpp)
	$(CXX) $(CXXFLAGS) -pthread $(SRC) -o $@

test: chess
	python3 tests/run_tests.py ./chess

clean:
	rm -f chess

.PHONY: test clean
