CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wno-unused-parameter
CPPFLAGS += $(shell sdl2-config --cflags 2>/dev/null)
LDLIBS = $(shell sdl2-config --libs 2>/dev/null || echo -lSDL2)

all: build/pico-park-rebuild

build/pico-park-rebuild: src/main.cpp data/stages.txt
	mkdir -p build
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) src/main.cpp -o $@ $(LDLIBS)

run: all
	./build/pico-park-rebuild

test: all
	./build/pico-park-rebuild --list >/dev/null
	./build/pico-park-rebuild --selftest stage_jump01 2 600
	./build/pico-park-rebuild --selftest stage_push01 2 600
	./build/pico-park-rebuild --selftest stage_coin01 2 600

clean:
	rm -rf build

.PHONY: all run test clean
