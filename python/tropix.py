"""Zero-copy Python ctypes bindings for tropix (64B-aligned Tropical Semiring solver)."""

from __future__ import annotations

import ctypes
import math
import os
from pathlib import Path
from typing import Iterable, Sequence, Tuple


class RawEdgeRecord(ctypes.Structure):
    _fields_ = [
        ("u", ctypes.c_uint32),
        ("v", ctypes.c_uint32),
        ("w", ctypes.c_double),
    ]


assert ctypes.sizeof(RawEdgeRecord) == 16


class TopologyArena(ctypes.Structure):
    _fields_ = [
        ("max_vertices", ctypes.c_uint32),
        ("max_edges", ctypes.c_uint32),
        ("vertex_count", ctypes.c_uint32),
        ("edge_count", ctypes.c_uint32),
        ("row_ptr", ctypes.POINTER(ctypes.c_uint32)),
        ("scratch_ptr", ctypes.POINTER(ctypes.c_uint32)),
        ("col_idx", ctypes.POINTER(ctypes.c_uint32)),
        ("weights", ctypes.POINTER(ctypes.c_double)),
        ("dist", ctypes.POINTER(ctypes.c_double)),
    ]


def _default_lib_path() -> Path:
    env = os.environ.get("TROPIX_LIB")
    if env:
        return Path(env)
    repo_root = Path(__file__).resolve().parent.parent
    for name in ("libtropical_engine.so", "libtropical_engine.dylib", "tropical_engine.dll"):
        candidate = repo_root / "build" / name
        if candidate.exists():
            return candidate
    return repo_root / "build" / "libtropical_engine.so"


class TropixEngine:
    """Thin ctypes handle around libtropical_engine.so."""

    def __init__(self, lib_path: str | Path | None = None) -> None:
        path = Path(lib_path) if lib_path is not None else _default_lib_path()
        self.lib = ctypes.CDLL(str(path))

        self.lib.topology_cpu_has_avx2.argtypes = []
        self.lib.topology_cpu_has_avx2.restype = ctypes.c_int

        self.lib.topology_arena_required_bytes.argtypes = [ctypes.c_uint32, ctypes.c_uint32]
        self.lib.topology_arena_required_bytes.restype = ctypes.c_size_t

        self.lib.topology_arena_init.argtypes = [
            ctypes.POINTER(TopologyArena),
            ctypes.c_void_p,
            ctypes.c_size_t,
            ctypes.c_uint32,
            ctypes.c_uint32,
        ]
        self.lib.topology_arena_init.restype = ctypes.c_int

        self.lib.topology_ingest_raw.argtypes = [
            ctypes.POINTER(TopologyArena),
            ctypes.c_void_p,
            ctypes.c_uint32,
            ctypes.c_uint32,
        ]
        self.lib.topology_ingest_raw.restype = ctypes.c_int

        self.lib.topology_solve_tropical.argtypes = [
            ctypes.POINTER(TopologyArena),
            ctypes.c_uint32,
        ]
        self.lib.topology_solve_tropical.restype = ctypes.c_int

        self.lib.topology_save_snapshot.argtypes = [
            ctypes.c_char_p,
            ctypes.POINTER(TopologyArena),
            ctypes.c_void_p,
        ]
        self.lib.topology_save_snapshot.restype = ctypes.c_int

        self.lib.topology_load_snapshot.argtypes = [
            ctypes.c_char_p,
            ctypes.POINTER(TopologyArena),
            ctypes.c_void_p,
            ctypes.c_size_t,
        ]
        self.lib.topology_load_snapshot.restype = ctypes.c_int

    @property
    def has_avx2(self) -> bool:
        return bool(self.lib.topology_cpu_has_avx2())

    def required_bytes(self, max_v: int, max_e: int) -> int:
        req = int(self.lib.topology_arena_required_bytes(max_v, max_e))
        if req == 0:
            raise ValueError(f"Invalid arena bounds: max_v={max_v}, max_e={max_e}")
        return req


class ZeroCopyArena:
    """64-byte aligned arena exposing zero-copy ctypes views over C11 CSR/dist memory."""

    def __init__(self, max_v: int, max_e: int, engine: TropixEngine | None = None) -> None:
        self.engine = engine or TropixEngine()
        self.max_v = max_v
        self.max_e = max_e
        self.arena_bytes = self.engine.required_bytes(max_v, max_e)

        # Over-allocate by 64 bytes and align base pointer to a 64B cache-line boundary
        self._raw_storage = (ctypes.c_uint8 * (self.arena_bytes + 64))()
        raw_addr = ctypes.addressof(self._raw_storage)
        self.aligned_addr = (raw_addr + 63) & ~63
        self.aligned_ptr = ctypes.c_void_p(self.aligned_addr)
        assert (self.aligned_addr & 0x3F) == 0

        self.arena = TopologyArena()
        rc = self.engine.lib.topology_arena_init(
            ctypes.byref(self.arena),
            self.aligned_ptr,
            self.arena_bytes,
            max_v,
            max_e,
        )
        if rc != 0:
            raise RuntimeError("topology_arena_init failed")

    def ingest_buffer(self, buf: ctypes.Array | memoryview | bytearray, record_count: int, vertex_count: int) -> None:
        """Zero-copy ingestion from any contiguous 16-byte (u32, u32, f64) buffer."""
        if isinstance(buf, ctypes.Array):
            ptr = ctypes.c_void_p(ctypes.addressof(buf))
        else:
            mv = memoryview(buf)
            if not mv.c_contiguous or mv.nbytes < record_count * 16:
                raise ValueError("Buffer must be C-contiguous and at least record_count * 16 bytes")
            char_buf = (ctypes.c_char * mv.nbytes).from_buffer(mv) if not mv.readonly else (ctypes.c_char * mv.nbytes).from_buffer_copy(mv)
            ptr = ctypes.c_void_p(ctypes.addressof(char_buf))

        rc = self.engine.lib.topology_ingest_raw(
            ctypes.byref(self.arena),
            ptr,
            record_count,
            vertex_count,
        )
        if rc != 0:
            raise ValueError("topology_ingest_raw rejected graph domain or bounds")

    def ingest_edges(self, edges: Sequence[Tuple[int, int, float]], vertex_count: int) -> None:
        """Pack edge tuples into a contiguous RawEdgeRecord array and ingest."""
        n = len(edges)
        arr = (RawEdgeRecord * n)(*(RawEdgeRecord(u, v, w) for u, v, w in edges))
        self.ingest_buffer(arr, n, vertex_count)

    def solve(self, source_vertex: int) -> int:
        """Solve tropical SSSP from source_vertex. Raises ValueError on negative cycle."""
        iters = int(self.engine.lib.topology_solve_tropical(ctypes.byref(self.arena), source_vertex))
        if iters < 0:
            raise ValueError("Negative-weight cycle detected or invalid source vertex")
        return iters

    @property
    def dist_view(self) -> ctypes.Array:
        """Zero-copy ctypes c_double array backed directly by arena->dist."""
        n = int(self.arena.vertex_count)
        addr = ctypes.addressof(self.arena.dist.contents)
        return (ctypes.c_double * n).from_address(addr)

    def save_snapshot(self, path: str | Path) -> None:
        rc = self.engine.lib.topology_save_snapshot(
            os.fsencode(path),
            ctypes.byref(self.arena),
            self.aligned_ptr,
        )
        if rc != 0:
            raise IOError(f"Failed to save snapshot to {path}")

    def load_snapshot(self, path: str | Path) -> None:
        rc = self.engine.lib.topology_load_snapshot(
            os.fsencode(path),
            ctypes.byref(self.arena),
            self.aligned_ptr,
            self.arena_bytes,
        )
        if rc != 0:
            raise IOError(f"Failed to load snapshot from {path}")


def _self_test() -> None:
    import tempfile
    import time

    eng = TropixEngine()
    arena = ZeroCopyArena(max_v=16, max_e=32, engine=eng)
    edges = [
        (0, 1, 4.0),
        (0, 2, 2.0),
        (2, 1, 1.0),
        (1, 3, 2.0),
        (2, 3, 5.0),
    ]
    arena.ingest_edges(edges, vertex_count=4)
    iters = arena.solve(0)
    dist = list(arena.dist_view)
    assert iters == 3, f"Expected 3 iters, got {iters}"
    assert dist == [0.0, 3.0, 2.0, 5.0], f"Unexpected dist: {dist}"

    # Verify zero-copy pointer identity & snapshot round-trip
    with tempfile.NamedTemporaryFile(suffix=".snap") as tmp:
        arena.save_snapshot(tmp.name)
        arena2 = ZeroCopyArena(max_v=16, max_e=32, engine=eng)
        arena2.load_snapshot(tmp.name)
        assert list(arena2.dist_view) == [0.0, 3.0, 2.0, 5.0]

    # Verify negative-cycle detection
    neg_arena = ZeroCopyArena(max_v=4, max_e=8, engine=eng)
    neg_arena.ingest_edges([(0, 1, 1.0), (1, 2, -3.0), (2, 0, 1.0)], vertex_count=3)
    try:
        neg_arena.solve(0)
        raise AssertionError("Expected negative-cycle ValueError")
    except ValueError:
        pass

    # 10,000-vertex / 50,000-edge zero-copy benchmark
    max_v, max_e = 10_000, 50_000
    bench = ZeroCopyArena(max_v=max_v, max_e=max_e, engine=eng)
    raw_edges = (RawEdgeRecord * max_e)()
    state = 0x421337
    for i in range(max_e):
        state = (state * 6364136223846793005 + 1442695040888963407) & 0xFFFFFFFFFFFFFFFF
        u = i % max_v
        hop = 1 + ((state >> 32) % 32)
        v = (u + hop) % max_v
        w = (1 + ((state >> 16) % 100)) * 0.25
        raw_edges[i].u = u
        raw_edges[i].v = v
        raw_edges[i].w = w

    t0 = time.perf_counter_ns()
    bench.ingest_buffer(raw_edges, max_e, max_v)
    t1 = time.perf_counter_ns()
    b_iters = bench.solve(0)
    t2 = time.perf_counter_ns()

    assert b_iters >= 1 and math.isfinite(bench.dist_view[9999]) and bench.dist_view[9999] > 0.0
    print(
        f"[PYTHON_CTYPES] avx2={eng.has_avx2} align=64B arena={bench.arena_bytes // 1024}KB | "
        f"ingest={(t1 - t0) // 1000}us solve={(t2 - t1) // 1000}us (iters={b_iters}) dist[9999]={bench.dist_view[9999]:.2f}"
    )


if __name__ == "__main__":
    _self_test()
