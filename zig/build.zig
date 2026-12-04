const std = @import("std");

pub fn build(b: *std.Build) void {
    const target = b.standardTargetOptions(.{});
    const optimize = b.standardOptimizeOption(.{});

    const exe = b.addExecutable(.{
        .name = "tropix-bench",
        .root_source_file = b.path("src/main.zig"),
        .target = target,
        .optimize = optimize,
    });
    exe.addIncludePath(b.path("../include"));
    exe.addCSourceFile(.{
        .file = b.path("../src/tropical_engine.c"),
        .flags = &.{ "-O3", "-Wall", "-Wextra", "-Werror", "-std=c11" },
    });
    exe.linkLibC();
    b.installArtifact(exe);

    const run_cmd = b.addRunArtifact(exe);
    run_cmd.step.dependOn(b.getInstallStep());
    const run_step = b.step("run", "Run the tropix benchmark CLI");
    run_step.dependOn(&run_cmd.step);
}
