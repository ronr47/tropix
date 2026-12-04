/* ============================================================================
- TOPOLOGICAL TROPICAL ENGINE (C11, Zero-Heap, Cache-Line Aligned)
- ============================================================================
- Invariants:
-   1. All buffers reside inside a single caller-owned 64-byte aligned arena.
-   2. Zero calls to malloc, calloc, realloc, or free occur in any execution path.
-   3. Every wire record is an exact 16-byte little-endian tuple (u, v, weight).
- ============================================================================ */

#include <stddef.h>
#include <stdint.h>
#include <math.h>
#include <string.h>
#include <stdio.h>

/* Architectural alignment constant matching standard 64-byte L1 cache lines. */
#define CACHE_LINE_BYTES 64u

/* Round byte count up to the nearest 64-byte cache-line boundary. */
static inline size_t align_up_64(size_t n) {
    return (n + (CACHE_LINE_BYTES - 1u)) & ~(size_t)(CACHE_LINE_BYTES - 1u);
}

/* Packed 16-byte raw ingestion record: (source: u32, target: u32, weight: f64). */
typedef struct {
    uint32_t u;
    uint32_t v;
    double   w;
} RawEdgeRecord;

_Static_assert(sizeof(RawEdgeRecord) == 16u, "RawEdgeRecord must be exactly 16 bytes");

/* Opaque flat arena handle binding contiguous CSR and tropical state arrays. */
typedef struct {
    uint32_t  max_vertices;
    uint32_t  max_edges;
    uint32_t  vertex_count;
    uint32_t  edge_count;
    uint32_t *row_ptr;     /* Length: max_vertices + 1 (64B aligned) */
    uint32_t *scratch_ptr; /* Length: max_vertices + 1 (64B aligned) */
    uint32_t *col_idx;     /* Length: max_edges        (64B aligned) */
    double   *weights;     /* Length: max_edges        (64B aligned) */
    double   *dist;        /* Length: max_vertices     (64B aligned) */
} TopologyArena;

/* Compute exact deterministic byte footprint required for (max_v, max_e).
- Returns 0 on invalid parameters or integer overflow. */
size_t topology_arena_required_bytes(uint32_t max_v, uint32_t max_e) {
    if (max_v == 0u || max_v > (uint32_t)INT32_MAX) {
        return 0u;
    }
    const size_t max_safe = SIZE_MAX - (CACHE_LINE_BYTES - 1u);

    size_t b_row     = ((size_t)max_v + 1u) * sizeof(uint32_t);
    size_t b_scratch = ((size_t)max_v + 1u) * sizeof(uint32_t);
    size_t b_col     = (size_t)max_e * sizeof(uint32_t);
    size_t b_weights = (size_t)max_e * sizeof(double);
    size_t b_dist    = (size_t)max_v * sizeof(double);

    if (b_row > max_safe || b_col > max_safe || b_weights > max_safe || b_dist > max_safe) {
        return 0u;
    }

    size_t sz_row     = align_up_64(b_row);
    size_t sz_scratch = align_up_64(b_scratch);
    size_t sz_col     = align_up_64(b_col);
    size_t sz_weights = align_up_64(b_weights);
    size_t sz_dist    = align_up_64(b_dist);

    size_t total = sz_row;
    if (SIZE_MAX - total < sz_scratch) return 0u;
    total += sz_scratch;
    if (SIZE_MAX - total < sz_col)     return 0u;
    total += sz_col;
    if (SIZE_MAX - total < sz_weights) return 0u;
    total += sz_weights;
    if (SIZE_MAX - total < sz_dist)    return 0u;
    total += sz_dist;

    return total;
}

/* Bind caller-supplied 64-byte aligned backing memory into a TopologyArena.
- Returns 0 on success, -1 if backing_mem is NULL, unaligned, or undersized. */
int topology_arena_init(
    TopologyArena *arena,
    void          *backing_mem,
    size_t         backing_bytes,
    uint32_t       max_v,
    uint32_t       max_e
) {
    if (!arena || !backing_mem) {
        return -1;
    }
    if (((uintptr_t)backing_mem & (CACHE_LINE_BYTES - 1u)) != 0u) {
        return -1;
    }
    size_t req = topology_arena_required_bytes(max_v, max_e);
    if (req == 0u || backing_bytes < req) {
        return -1;
    }

    uint8_t *base = (uint8_t *)backing_mem;
    size_t offset = 0u;

    arena->max_vertices = max_v;
    arena->max_edges    = max_e;
    arena->vertex_count = 0u;
    arena->edge_count   = 0u;

    arena->row_ptr = (uint32_t *)(base + offset);
    offset += align_up_64(((size_t)max_v + 1u) * sizeof(uint32_t));

    arena->scratch_ptr = (uint32_t *)(base + offset);
    offset += align_up_64(((size_t)max_v + 1u) * sizeof(uint32_t));

    arena->col_idx = (uint32_t *)(base + offset);
    offset += align_up_64((size_t)max_e * sizeof(uint32_t));

    arena->weights = (double *)(base + offset);
    offset += align_up_64((size_t)max_e * sizeof(double));

    arena->dist = (double *)(base + offset);
    return 0;
}

/* Uncoupled Ingestion Morphism:
- Validates raw 16-byte records and constructs canonical CSR layout in two
- linear passes without heap allocation. Returns 0 on success, -1 on domain error. */
int topology_ingest_raw(
    TopologyArena       *arena,
    const RawEdgeRecord *records,
    uint32_t             record_count,
    uint32_t             vertex_count
) {
    if (!arena || (!records && record_count > 0u)) {
        return -1;
    }
    if (vertex_count == 0u || vertex_count > arena->max_vertices || record_count > arena->max_edges) {
        return -1;
    }

    arena->vertex_count = 0u;
    arena->edge_count   = 0u;

    /* Zero degree counters: row_ptr[0..vertex_count] = 0 */
    memset(arena->row_ptr, 0, ((size_t)vertex_count + 1u) * sizeof(uint32_t));

    /* Pass 1: Validate invariants and accumulate out-degrees at row_ptr[u + 1]. */
    for (uint32_t i = 0u; i < record_count; ++i) {
        RawEdgeRecord rec;
        memcpy(&rec, &records[i], sizeof(RawEdgeRecord));
        if (rec.u >= vertex_count || rec.v >= vertex_count || isnan(rec.w)) {
            return -1;
        }
        arena->row_ptr[rec.u + 1u] += 1u;
    }

    /* Prefix sum: transform out-degrees into CSR row start offsets. */
    for (uint32_t u = 0u; u < vertex_count; ++u) {
        arena->row_ptr[u + 1u] += arena->row_ptr[u];
    }

    /* Copy row_ptr into scratch_ptr as write cursors for Pass 2 scatter. */
    memcpy(arena->scratch_ptr, arena->row_ptr, ((size_t)vertex_count + 1u) * sizeof(uint32_t));

    /* Pass 2: Scatter target indices and weights into contiguous CSR slices. */
    for (uint32_t i = 0u; i < record_count; ++i) {
        RawEdgeRecord rec;
        memcpy(&rec, &records[i], sizeof(RawEdgeRecord));
        uint32_t dst = arena->scratch_ptr[rec.u];
        arena->col_idx[dst] = rec.v;
        arena->weights[dst] = rec.w;
        arena->scratch_ptr[rec.u] = dst + 1u;
    }

    arena->vertex_count = vertex_count;
    arena->edge_count   = record_count;
    return 0;
}

/* Tropical Semiring Fixed-Point Solver:
- Computes shortest paths from source_vertex under (R U {+inf}, min, +).
- Returns iteration count >= 1 on convergence, or -1 if a negative cycle exists. */
int topology_solve_tropical(TopologyArena *arena, uint32_t source_vertex) {
    if (!arena || source_vertex >= arena->vertex_count) {
        return -1;
    }

    const uint32_t n = arena->vertex_count;
    for (uint32_t v = 0u; v < n; ++v) {
        arena->dist[v] = INFINITY;
    }
    arena->dist[source_vertex] = 0.0;

    /* At most (N - 1) relaxation sweeps are needed for convergence;
- an N-th sweep with mutations proves a negative-weight cycle. */
    for (uint32_t iter = 1u; iter <= n; ++iter) {
        uint32_t changed = 0u;

        for (uint32_t u = 0u; u < n; ++u) {
            const double du = arena->dist[u];
            if (isinf(du) && du > 0.0) {
                continue;
            }

            const uint32_t start = arena->row_ptr[u];
            const uint32_t end   = arena->row_ptr[u + 1u];

            for (uint32_t e = start; e < end; ++e) {
                const uint32_t v    = arena->col_idx[e];
                const double   cand = du + arena->weights[e];
                const double   old  = arena->dist[v];

                /* Branchless tropical addition (min) via conditional selection. */
                const uint32_t improved = (cand < old) ? 1u : 0u;
                arena->dist[v] = improved ? cand : old;
                changed |= improved;
            }
        }

        if (changed == 0u) {
            return (int)iter;
        }
        if (iter == n) {
            return -1; /* Negative-weight cycle detected */
        }
    }

    return -1;
}

/* ============================================================================
- Persistence Helpers (Raw Wire Dump & Zero-Parse Arena Snapshot)
- ============================================================================ */

typedef struct {
    uint32_t max_vertices;
    uint32_t max_edges;
    uint32_t vertex_count;
    uint32_t edge_count;
    uint64_t arena_bytes;
} ArenaSnapshotHeader;

int topology_save_raw(const char *path, const RawEdgeRecord *records, uint32_t count) {
    if (!path || (!records && count > 0u)) return -1;
    FILE *fp = fopen(path, "wb");
    if (!fp) return -1;

    size_t written = (count > 0u) ? fwrite(records, sizeof(RawEdgeRecord), count, fp) : 0u;
    int err = fclose(fp);
    return (written == count && err == 0) ? 0 : -1;
}

int topology_save_snapshot(const char *path, const TopologyArena *arena, const void *backing_mem) {
    if (!path || !arena || !backing_mem) return -1;

    size_t total_bytes = topology_arena_required_bytes(arena->max_vertices, arena->max_edges);
    if (total_bytes == 0u) return -1;

    FILE *fp = fopen(path, "wb");
    if (!fp) return -1;

    ArenaSnapshotHeader hdr = {
        .max_vertices = arena->max_vertices,
        .max_edges    = arena->max_edges,
        .vertex_count = arena->vertex_count,
        .edge_count   = arena->edge_count,
        .arena_bytes  = (uint64_t)total_bytes
    };

    if (fwrite(&hdr, sizeof(hdr), 1, fp) != 1 ||
        fwrite(backing_mem, 1, total_bytes, fp) != total_bytes) {
        fclose(fp);
        return -1;
    }

    return (fclose(fp) == 0) ? 0 : -1;
}

int topology_load_snapshot(const char *path, TopologyArena *arena, void *backing_mem, size_t backing_bytes) {
    if (!path || !arena || !backing_mem) return -1;

    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;

    ArenaSnapshotHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1, fp) != 1) {
        fclose(fp);
        return -1;
    }

    if (topology_arena_init(arena, backing_mem, backing_bytes, hdr.max_vertices, hdr.max_edges) != 0) {
        fclose(fp);
        return -1;
    }

    if (fread(backing_mem, 1, (size_t)hdr.arena_bytes, fp) != (size_t)hdr.arena_bytes) {
        fclose(fp);
        return -1;
    }

    arena->vertex_count = hdr.vertex_count;
    arena->edge_count   = hdr.edge_count;
    return (fclose(fp) == 0) ? 0 : -1;
}
