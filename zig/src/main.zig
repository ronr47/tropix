const std = @import("std");
const tropical = @import("tropical.zig");

pub fn main() !void {
    std.debug.print("tropix v0.1.0 :: Zero-Allocation Tropical Semiring Solver\n", .{});
    try tropical.benchmarkSparseGraph();
}
