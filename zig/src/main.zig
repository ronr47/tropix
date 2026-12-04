const std = @import("std");
const tropical = @import("tropical.zig");

pub fn main() !void {
    const simd = if (tropical.topology_cpu_has_avx2() != 0) "AVX2" else "C11-Scalar";
    std.debug.print("tropix v0.1.2 :: Zero-Allocation Tropical Semiring Solver [kernel={s}]\n", .{simd});
    try tropical.benchmarkSparseGraph();
}
