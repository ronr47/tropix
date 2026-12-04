.PHONY: all test dist clean

CC ?= gcc
AR ?= ar
RUSTC ?= rustc
ZIG ?= zig
CFLAGS ?= -O3 -Wall -Wextra -Werror -std=c11 -Iinclude

all: build/libtropical_engine.a

build/libtropical_engine.a: src/tropical_engine.c include/tropical_engine.h
	mkdir -p build
	$(CC) $(CFLAGS) -c src/tropical_engine.c -o build/tropical_engine.o
	$(AR) rcs $@ build/tropical_engine.o

test: build/libtropical_engine.a
	$(RUSTC) --edition 2021 --test -O -L build -l static=tropical_engine rust/src/lib.rs -o build/tropix_rust_test
	./build/tropix_rust_test
	cd zig && $(ZIG) build run

dist: build/libtropical_engine.a
	mkdir -p dist
	tar --exclude='.zig-cache' --exclude='zig-out' --exclude='target' -czf dist/tropix-v0.1.2-src.tar.gz include src rust zig Makefile README.md LICENSE

clean:
	rm -rf build dist zig/zig-out zig/.zig-cache rust/target
