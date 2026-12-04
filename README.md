# tropix

**Zero-allocation, cache-line aligned (64B) Tropical Semiring $(\min, +)$ graph solver in C11 with native Rust and Zig FFI bindings.**

`tropix` packs Compressed Sparse Row (CSR) adjacency arrays, scratch counters, edge weights, and shortest-path distance buffers into a single caller-supplied 64-byte aligned memory block. After `topology_arena_init`, **zero heap allocations** occur during ingestion, solving, negative-cycle detection, or binary snapshot serialization.

## Highlights
- **Zero-Allocation Arena:** Deterministic memory footprint computed upfront via `topology_arena_required_bytes(max_v, max_e)`.
- **64-Byte Cache Alignment:** All internal CSR arrays (`row_ptr`, `col_idx`, `weights`, `dist`) are aligned to 64-byte cache lines.
- **Negative Cycle Detection:** Built-in Bellman-Ford relaxation bound check returns `-1` immediately if a negative-weight cycle exists.
- **Cross-Language Binary Snapshots:** Serialize a solved arena in Rust and reload it directly into Zig (or C) with zero parsing overhead.

## Benchmark (Intel Lunar Lake x86_64)
- **Graph Size:** `10,000` vertices, `50,000` directed edges
- **Arena Footprint:** `742 KB` (L2 cache resident)
- **CSR Ingest:** `~300 µs`
- **Tropical SSSP Solve:** `~620 µs`

## Quickstart

```bash
# Build C11 static library, run Rust unit tests, and run the Zig 10K benchmark
make test

# Package release tarball
make dist
