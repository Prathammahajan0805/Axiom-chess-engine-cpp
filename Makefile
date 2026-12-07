EXE      ?= chess
CXX      ?= g++
ARCH     ?= native
CXXFLAGS ?= -O3 -std=c++17 -Wall -Wextra -DNDEBUG -flto=auto

ifeq ($(ARCH),native)
    ARCHFLAGS = -march=native
else ifeq ($(ARCH),x86-64-avx2)
    ARCHFLAGS = -march=x86-64-v3
else ifeq ($(ARCH),x86-64-modern)
    ARCHFLAGS = -march=x86-64-v2 -mpopcnt
else ifeq ($(ARCH),arm64)
    ARCHFLAGS = -mcpu=apple-m1
else
    ARCHFLAGS =
endif

LDFLAGS = -pthread -flto=auto
ifeq ($(OS),Windows_NT)
    EXE := $(EXE).exe
    LDFLAGS += -static
    RUN_EXE = $(EXE)
else
    RUN_EXE = ./$(EXE)
endif

SRC = $(filter-out bitboards/generateMagic_numbers.cpp,$(wildcard bitboards/*.cpp))
HDR = $(wildcard bitboards/*.h bitboards/*.hpp)

all: $(EXE)

$(EXE): $(SRC) $(HDR)
	$(CXX) $(CXXFLAGS) $(ARCHFLAGS) $(SRC) $(LDFLAGS) -o $@

pgo:
	rm -f *.gcda bitboards/*.gcda
	$(CXX) $(CXXFLAGS) $(ARCHFLAGS) -fprofile-generate $(SRC) $(LDFLAGS) -o $(EXE)
	$(RUN_EXE) bench
	$(CXX) $(CXXFLAGS) $(ARCHFLAGS) -fprofile-use -Wno-missing-profile -fno-peel-loops -fno-tracer $(SRC) $(LDFLAGS) -o $(EXE)
	rm -f *.gcda bitboards/*.gcda

test: $(EXE)
	python3 tests/run_tests.py ./$(EXE)

clean:
	rm -f $(EXE) $(EXE).exe chess chess.exe *.gcda bitboards/*.gcda

.PHONY: all pgo test clean