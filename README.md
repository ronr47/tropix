# tropix

[![CI](https://github.com/ronr47/tropix/actions/workflows/ci.yml/badge.svg)](https://github.com/ronr47/tropix/actions/workflows/ci.yml)

**Zero-allocation, cache-line aligned (64B) Tropical Semiring $(\min, +)$ graph solver in C11 (with runtime-dispatched AVX2 SIMD) and native Rust, Zig, and Python bindings.**

`tropix` packs Compressed Sparse Row (CSR) adjacency arrays, scratch counters, edge weights, and shortest-path distance buffers into a single caller-supplied 64-byte aligned memory block. After `topology_arena_init`, **zero heap allocations** occur during ingestion, solving, negative-cycle detection, or binary snapshot serialization.

## Highlights
- **Zero-Allocation Arena:** Deterministic memory footprint computed upfront via `topology_arena_required_bytes(max_v, max_e)`.
- **Runtime AVX2 SIMD Dispatch:** Dependency-free `cpuid`/`xgetbv` detection accelerates edge relaxation with a portable C11 scalar fallback (`-DTROPIX_NO_AVX2`).
- **64-Byte Cache Alignment:** All internal CSR arrays (`row_ptr`, `col_idx`, `weights`, `dist`) are aligned to 64-byte cache lines.
- **Negative Cycle Detection:** Built-in Bellman-Ford relaxation bound check returns `-1` immediately if a negative-weight cycle exists.
- **Cross-Language Binary Snapshots:** Serialize a solved arena in Rust or Python and reload it directly into Zig or C with zero parsing overhead.

## Benchmark (Intel Lunar Lake x86_64)
- **Graph Size:** `10,000` vertices, `50,000` directed edges
- **Arena Footprint:** `742 KB` (L2 cache resident)
- **CSR Ingest:** `~224–339 µs`
- **Tropical SSSP Solve:** `~440–560 µs` (AVX2)

## Usage

### Rust (`no_std`-compatible FFI)
```rust
use tropix::{solve_shortest_paths, AlignedArenaBlock, RawEdgeRecord};

let mut backing = AlignedArenaBlock::<4096>::zeroed();
let edges = [
    RawEdgeRecord { u: 0, v: 1, w: 4.0 },
    RawEdgeRecord { u: 0, v: 2, w: 2.0 },
    RawEdgeRecord { u: 2, v: 1, w: 1.0 },
];
let mut dist = [f64::INFINITY; 3];
let iters = solve_shortest_paths(&mut backing, 16, 32, 3, &edges, 0, &mut dist).unwrap();
assert_eq!(dist, [0.0, 3.0, 2.0]);
```

### Zig (`0.14+`)
```zig
var backing: [4096]u8 align(64) = [_]u8{0} ** 4096;
var arena = TopologyArena{};
_ = topology_arena_init(&arena, &backing, backing.len, 16, 32);
_ = topology_ingest_raw(&arena, &edges, edges.len, 3);
const iters = topology_solve_tropical(&arena, 0);
```

### Python (Zero-Copy `ctypes`)
```python
from python.tropix import ZeroCopyArena

arena = ZeroCopyArena(max_v=16, max_e=32)
arena.ingest_edges([(0, 1, 4.0), (0, 2, 2.0), (2, 1, 1.0)], vertex_count=3)
iters = arena.solve(0)
assert list(arena.dist_view) == [0.0, 3.0, 2.0]
```

## Build & Test
```bash
make test
make dist
```
