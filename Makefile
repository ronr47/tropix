.PHONY: all test dist clean

CC ?= gcc
AR ?= ar
RUSTC ?= rustc
ZIG ?= zig
PYTHON ?= python3
CFLAGS ?= -O3 -Wall -Wextra -Werror -std=c11
override CFLAGS += -Iinclude

all: build/libtropical_engine.a build/libtropical_engine.so

build/libtropical_engine.a: src/tropical_engine.c include/tropical_engine.h
	mkdir -p build
	$(CC) $(CFLAGS) -c src/tropical_engine.c -o build/tropical_engine.o
	$(AR) rcs $@ build/tropical_engine.o

build/libtropical_engine.so: src/tropical_engine.c include/tropical_engine.h
	mkdir -p build
	$(CC) $(CFLAGS) -fPIC -shared src/tropical_engine.c -o $@

test: all
	$(RUSTC) --edition 2021 --test -O -L build -l static=tropical_engine rust/src/lib.rs -o build/tropix_rust_test
	./build/tropix_rust_test
	$(PYTHON) python/tropix.py
	cd zig && $(ZIG) build run

dist: all
	mkdir -p dist
	tar --exclude='.zig-cache' --exclude='zig-out' --exclude='target' --exclude='__pycache__' --exclude='*.egg-info' -czf dist/tropix-v0.1.2-src.tar.gz include src rust zig python docs pyproject.toml setup.py Makefile README.md LICENSE

clean:
	rm -rf build dist zig/zig-out zig/.zig-cache rust/target python/__pycache__ python/*.egg-info
