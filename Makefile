CC ?= gcc
AR ?= ar
CFLAGS ?= -O3 -Wall -Wextra -Werror -std=c11 -Iinclude

all: build/libtropical_engine.a

build/libtropical_engine.a: src/tropical_engine.c include/tropical_engine.h
	mkdir -p build
	$(CC) $(CFLAGS) -c src/tropical_engine.c -o build/tropical_engine.o
	$(AR) rcs $@ build/tropical_engine.o

test: build/libtropical_engine.a
	cd rust && cargo test --release
	cd zig && zig build run

dist: build/libtropical_engine.a
	mkdir -p dist
	tar -czf dist/tropix-v0.1.0-src.tar.gz include src rust zig Makefile README.md LICENSE

clean:
	rm -rf build dist zig/zig-out zig/.zig-cache rust/target
