CXX ?= g++
CXXFLAGS ?= -O3 -std=c++17 -Wall -Wextra -pthread
PREFIX ?= /usr

SRC := $(wildcard src/*.cpp)
HDR := $(wildcard src/*.hpp)
TEST_SRC := $(filter-out src/main.cpp,$(SRC))

rnglitch: $(SRC) $(HDR)
	$(CXX) $(CXXFLAGS) $(SRC) -o $@

test: tests/test_main.cpp $(TEST_SRC) $(HDR)
	$(CXX) $(CXXFLAGS) tests/test_main.cpp $(TEST_SRC) -o tests/test_rnglitch
	./tests/test_rnglitch

demo-file: rnglitch
	./rnglitch --demo --output demo.mp4 --max-frames 150 --fast

demo-gui: rnglitch
	./rnglitch --demo --output none

install: rnglitch
	install -Dm755 rnglitch $(DESTDIR)$(PREFIX)/bin/rnglitch

clean:
	rm -f rnglitch tests/test_rnglitch

.PHONY: test demo-file demo-gui install clean
