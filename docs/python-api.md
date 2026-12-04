# Python Zero-Copy API (`python/tropix.py`)

`python/tropix.py` provides zero-dependency `ctypes` bindings over `libtropical_engine.so` (or `.dylib` / `.dll`). All graph CSR arrays and distance vectors live inside a single 64-byte cache-line aligned buffer with zero Python-side heap copying after initialization.

## Classes & Methods

### `TropixEngine(lib_path: str | Path | None = None)`
Loads the native shared library (`$TROPIX_LIB`, or auto-discovers `build/libtropical_engine.{so,dylib,dll}`).
- **`has_avx2 -> bool`**: Returns `True` if the runtime `cpuid` + `xgetbv` probe detected OS-enabled AVX2 SIMD support.
- **`required_bytes(max_v: int, max_e: int) -> int`**: Returns the exact 64-byte aligned arena footprint required for `(max_v, max_e)`. Raises `ValueError` on invalid or overflowing bounds.

### `ZeroCopyArena(max_v: int, max_e: int, engine: TropixEngine | None = None)`
Allocates `required_bytes + 64` bytes via `ctypes`, aligns the base pointer to `(addr + 63) & ~63`, and binds a `TopologyArena` structure.
- **`ingest_edges(edges: Sequence[tuple[int, int, float]], vertex_count: int) -> None`**: Packs `(u, v, w)` tuples into a contiguous 16-byte `RawEdgeRecord` array and builds the CSR structure in two linear passes.
- **`ingest_buffer(buf: ctypes.Array | memoryview | bytearray, record_count: int, vertex_count: int) -> None`**: Zero-copy ingestion directly from any C-contiguous 16-byte `(uint32, uint32, float64)` buffer (including NumPy structured arrays or `mmap` regions).
- **`solve(source_vertex: int) -> int`**: Computes shortest paths under the $(\min, +)$ Tropical Semiring. Returns the convergence iteration count ($\ge 1$), or raises `ValueError` if a negative-weight cycle is reachable.
- **`dist_view -> ctypes.Array`**: Returns a zero-copy `(ctypes.c_double * vertex_count)` view backed directly by `arena->dist`. Indexing `arena.dist_view[v]` reads C memory in-place without copying.
- **`save_snapshot(path: str | Path) -> None`** / **`load_snapshot(path: str | Path) -> None`**: Writes or restores the binary arena snapshot (`ArenaSnapshotHeader` + raw aligned arena bytes), interoperable with C11, Rust, and Zig.
