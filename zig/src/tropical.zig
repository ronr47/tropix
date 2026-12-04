const std = @import("std");

pub const RawEdgeRecord = extern struct {
    u: u32,
    v: u32,
    w: f64,
};

pub const TopologyArena = extern struct {
    max_vertices: u32 = 0,
    max_edges: u32 = 0,
    vertex_count: u32 = 0,
    edge_count: u32 = 0,
    row_ptr: ?[*]u32 = null,
    scratch_ptr: ?[*]u32 = null,
    col_idx: ?[*]u32 = null,
    weights: ?[*]f64 = null,
    dist: ?[*]f64 = null,
};

pub extern "c" fn topology_cpu_has_avx2() c_int;
pub extern "c" fn topology_arena_required_bytes(max_v: u32, max_e: u32) usize;
pub extern "c" fn topology_arena_init(
    arena: *TopologyArena,
    backing_mem: [*]u8,
    backing_bytes: usize,
    max_v: u32,
    max_e: u32,
) c_int;
pub extern "c" fn topology_ingest_raw(
    arena: *TopologyArena,
    records: [*]const RawEdgeRecord,
    record_count: u32,
    vertex_count: u32,
) c_int;
pub extern "c" fn topology_solve_tropical(arena: *TopologyArena, source_vertex: u32) c_int;
pub extern "c" fn topology_load_snapshot(
    path: [*:0]const u8,
    arena: *TopologyArena,
    backing_mem: *anyopaque,
    backing_bytes: usize,
) c_int;

pub fn verifyCrossLangSnapshot() !void {
    var backing: [4096]u8 align(64) = [_]u8{0} ** 4096;
    var arena = TopologyArena{};

    if (topology_load_snapshot("/tmp/tropical_rust.snap", &arena, &backing, backing.len) != 0) {
        return error.SnapshotLoadFailed;
    }

    const dist = arena.dist.?[0..arena.vertex_count];
    if (dist.len != 4 or dist[0] != 0.0 or dist[1] != 3.0 or dist[2] != 2.0 or dist[3] != 5.0) {
        return error.SnapshotParityMismatch;
    }

    std.debug.print(
        "[ZIG_SNAP_VERIFY] Loaded Rust snapshot -> v={d} e={d} dist=[{d:.1}, {d:.1}, {d:.1}, {d:.1}]\n",
        .{ arena.vertex_count, arena.edge_count, dist[0], dist[1], dist[2], dist[3] },
    );
}

pub fn benchmarkSparseGraph() !void {
    const max_v: u32 = 10_000;
    const max_e: u32 = 50_000;
    const req = topology_arena_required_bytes(max_v, max_e);

    const backing = try std.heap.page_allocator.alignedAlloc(u8, 64, req);
    defer std.heap.page_allocator.free(backing);
    @memset(backing, 0);

    var arena = TopologyArena{};
    if (topology_arena_init(&arena, backing.ptr, backing.len, max_v, max_e) != 0) {
        return error.BenchArenaInitFailed;
    }

    const edges = try std.heap.page_allocator.alloc(RawEdgeRecord, max_e);
    defer std.heap.page_allocator.free(edges);

    var prng = std.Random.DefaultPrng.init(0x42_1337);
    const rand = prng.random();
    for (edges, 0..) |*edge, idx| {
        const u: u32 = @intCast(idx % max_v);
        const hop: u32 = rand.intRangeAtMost(u32, 1, 32);
        const v: u32 = (u + hop) % max_v;
        const w: f64 = @as(f64, @floatFromInt(rand.intRangeAtMost(u32, 1, 100))) * 0.25;
        edge.* = .{ .u = u, .v = v, .w = w };
    }

    var timer = try std.time.Timer.start();
    if (topology_ingest_raw(&arena, edges.ptr, max_e, max_v) != 0) {
        return error.BenchIngestFailed;
    }
    const ingest_ns = timer.lap();

    const iters = topology_solve_tropical(&arena, 0);
    const solve_ns = timer.read();
    if (iters < 0) return error.BenchNegativeCycle;

    std.debug.print(
        "[ZIG_BENCH_10K] V={d} E={d} arena={d}KB | ingest={d}us solve={d}us (iters={d}) dist[9999]={d:.2}\n",
        .{ max_v, max_e, req / 1024, ingest_ns / 1000, solve_ns / 1000, iters, arena.dist.?[9999] },
    );
}

pub fn verifyZeroAllocSolve() !void {
    try verifyCrossLangSnapshot();
    try benchmarkSparseGraph();
}
