CC      := gcc
CFLAGS  := -std=c11 -Wall -Wextra -Werror -g -Isrc
TARGET  := crux

HDRS    := $(wildcard src/*.h)
SRCS    := $(wildcard src/*.c)
OBJS    := $(patsubst src/%.c, build/%.o, $(SRCS))

.PHONY: all clean test bench

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^

build/%.o: src/%.c $(HDRS) | build
	$(CC) $(CFLAGS) -c $< -o $@

build:
	mkdir -p build

test: $(TARGET)
	@bash tests/run_tests.sh

bench: $(TARGET)
	@bash benchmarks/run_bench.sh

clean:
	rm -rf build $(TARGET)
