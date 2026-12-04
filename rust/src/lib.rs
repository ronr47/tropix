use std::ffi::{c_char, c_void, CString};
use std::ptr;

#[repr(C)]
#[derive(Debug, Copy, Clone, PartialEq)]
pub struct RawEdgeRecord {
    pub u: u32,
    pub v: u32,
    pub w: f64,
}

#[repr(C)]
pub struct TopologyArena {
    pub max_vertices: u32,
    pub max_edges: u32,
    pub vertex_count: u32,
    pub edge_count: u32,
    pub row_ptr: *mut u32,
    pub scratch_ptr: *mut u32,
    pub col_idx: *mut u32,
    pub weights: *mut f64,
    pub dist: *mut f64,
}

#[repr(C, align(64))]
pub struct AlignedArenaBlock<const N: usize>(pub [u8; N]);

impl<const N: usize> AlignedArenaBlock<N> {
    pub const fn zeroed() -> Self {
        Self([0u8; N])
    }
}

extern "C" {
    pub fn topology_cpu_has_avx2() -> i32;
    pub fn topology_arena_required_bytes(max_v: u32, max_e: u32) -> usize;
    pub fn topology_arena_init(arena: *mut TopologyArena, backing_mem: *mut u8, backing_bytes: usize, max_v: u32, max_e: u32) -> i32;
    pub fn topology_ingest_raw(arena: *mut TopologyArena, records: *const RawEdgeRecord, record_count: u32, vertex_count: u32) -> i32;
    pub fn topology_solve_tropical(arena: *mut TopologyArena, source_vertex: u32) -> i32;
    pub fn topology_save_snapshot(path: *const c_char, arena: *const TopologyArena, backing_mem: *const c_void) -> i32;
    pub fn topology_load_snapshot(path: *const c_char, arena: *mut TopologyArena, backing_mem: *mut c_void, backing_bytes: usize) -> i32;
}

pub fn solve_shortest_paths<const N: usize>(
    backing: &mut AlignedArenaBlock<N>,
    max_v: u32,
    max_e: u32,
    vertex_count: u32,
    edges: &[RawEdgeRecord],
    source: u32,
    out_dist: &mut [f64],
) -> Result<u32, &'static str> {
    let ptr = backing.0.as_mut_ptr();
    if (ptr as usize & 0x3F) != 0 {
        return Err("Backing arena is not 64-byte aligned");
    }
    let req = unsafe { topology_arena_required_bytes(max_v, max_e) };
    if req == 0 || req > N || (vertex_count as usize) > out_dist.len() {
        return Err("Arena capacity exceeded");
    }
    let mut arena = TopologyArena {
        max_vertices: 0, max_edges: 0, vertex_count: 0, edge_count: 0,
        row_ptr: ptr::null_mut(), scratch_ptr: ptr::null_mut(),
        col_idx: ptr::null_mut(), weights: ptr::null_mut(), dist: ptr::null_mut(),
    };
    unsafe {
        if topology_arena_init(&mut arena, ptr, N, max_v, max_e) != 0 {
            return Err("Arena initialization failed");
        }
        if topology_ingest_raw(&mut arena, edges.as_ptr(), edges.len() as u32, vertex_count) != 0 {
            return Err("Graph ingestion failed");
        }
        let iters = topology_solve_tropical(&mut arena, source);
        if iters < 0 {
            return Err("Negative cycle detected or invalid source vertex");
        }
        ptr::copy_nonoverlapping(arena.dist, out_dist.as_mut_ptr(), vertex_count as usize);
        Ok(iters as u32)
    }
}

pub fn save_snapshot<const N: usize>(path: &str, arena: &TopologyArena, backing: &AlignedArenaBlock<N>) -> Result<(), &'static str> {
    let c_path = CString::new(path).map_err(|_| "Invalid path")?;
    let rc = unsafe { topology_save_snapshot(c_path.as_ptr(), arena, backing.0.as_ptr() as *const c_void) };
    if rc == 0 { Ok(()) } else { Err("Failed to save snapshot") }
}

pub fn load_snapshot<const N: usize>(path: &str, arena: &mut TopologyArena, backing: &mut AlignedArenaBlock<N>) -> Result<(), &'static str> {
    let c_path = CString::new(path).map_err(|_| "Invalid path")?;
    let rc = unsafe { topology_load_snapshot(c_path.as_ptr(), arena, backing.0.as_mut_ptr() as *mut c_void, N) };
    if rc == 0 { Ok(()) } else { Err("Failed to load snapshot") }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_tropical_sssp() {
        let mut backing = AlignedArenaBlock::<4096>::zeroed();
        let edges = [
            RawEdgeRecord { u: 0, v: 1, w: 4.0 },
            RawEdgeRecord { u: 0, v: 2, w: 2.0 },
            RawEdgeRecord { u: 2, v: 1, w: 1.0 },
            RawEdgeRecord { u: 1, v: 3, w: 2.0 },
            RawEdgeRecord { u: 2, v: 3, w: 5.0 },
        ];
        let mut dist = [f64::INFINITY; 4];
        let iters = solve_shortest_paths(&mut backing, 16, 32, 4, &edges, 0, &mut dist).unwrap();
        assert_eq!(iters, 3);
        assert_eq!(dist, [0.0, 3.0, 2.0, 5.0]);
    }
}

pub fn cpu_has_avx2() -> bool {
    unsafe { topology_cpu_has_avx2() != 0 }
}
