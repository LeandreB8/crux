CC      := gcc
CFLAGS  := -std=c11 -Wall -Wextra -Werror -g -Isrc
TARGET  := crux

SRCS    := $(wildcard src/*.c)
OBJS    := $(patsubst src/%.c, build/%.o, $(SRCS))

.PHONY: all clean test

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^

build/%.o: src/%.c | build
	$(CC) $(CFLAGS) -c $< -o $@

build:
	mkdir -p build

test: $(TARGET)
	@bash tests/run_tests.sh

clean:
	rm -rf build $(TARGET)
