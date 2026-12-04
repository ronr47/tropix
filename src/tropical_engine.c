/* ============================================================================
 * TOPOLOGICAL TROPICAL ENGINE (C11, Zero-Heap, Cache-Line Aligned, AVX2)
 * ============================================================================
 * Invariants:
 *   1. All buffers reside inside a single caller-owned 64-byte aligned arena.
 *   2. Zero calls to malloc, calloc, realloc, or free occur in any execution path.
 *   3. Every wire record is an exact 16-byte little-endian tuple (u, v, weight).
 *   4. Optional AVX2 SIMD relaxation dispatches at runtime with C11 fallback.
 * ============================================================================ */

#include <stddef.h>
#include <stdint.h>
#include <math.h>
#include <string.h>
#include <stdio.h>

#if !defined(TROPIX_NO_AVX2) && (defined(__x86_64__) || defined(_M_X64)) && (defined(__GNUC__) || defined(__clang__))
#include <immintrin.h>
#define TROPIX_HAS_X86_AVX2_DISPATCH 1
#else
#define TROPIX_HAS_X86_AVX2_DISPATCH 0
#endif

#define CACHE_LINE_BYTES 64u

static inline size_t align_up_64(size_t n) {
    return (n + (CACHE_LINE_BYTES - 1u)) & ~(size_t)(CACHE_LINE_BYTES - 1u);
}

typedef struct {
    uint32_t u;
    uint32_t v;
    double   w;
} RawEdgeRecord;

_Static_assert(sizeof(RawEdgeRecord) == 16u, "RawEdgeRecord must be exactly 16 bytes");

typedef struct {
    uint32_t  max_vertices;
    uint32_t  max_edges;
    uint32_t  vertex_count;
    uint32_t  edge_count;
    uint32_t *row_ptr;
    uint32_t *scratch_ptr;
    uint32_t *col_idx;
    double   *weights;
    double   *dist;
} TopologyArena;

int topology_cpu_has_avx2(void) {
#if TROPIX_HAS_X86_AVX2_DISPATCH
    unsigned int eax, ebx, ecx, edx;
    __asm__ __volatile__("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1), "c"(0));
    /* Check OSXSAVE (ECX bit 27) and AVX (ECX bit 28) */
    if ((ecx & ((1u << 27) | (1u << 28))) != ((1u << 27) | (1u << 28))) {
        return 0;
    }
    unsigned int xcr0_lo, xcr0_hi;
    __asm__ __volatile__("xgetbv" : "=a"(xcr0_lo), "=d"(xcr0_hi) : "c"(0));
    /* Verify OS saves XMM (bit 1) and YMM (bit 2) state */
    if ((xcr0_lo & 0x6u) != 0x6u) {
        return 0;
    }
    __asm__ __volatile__("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7), "c"(0));
    /* Check AVX2 (EBX bit 5) */
    return (ebx & (1u << 5)) ? 1 : 0;
#else
    return 0;
#endif
}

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

    memset(arena->row_ptr, 0, ((size_t)vertex_count + 1u) * sizeof(uint32_t));

    for (uint32_t i = 0u; i < record_count; ++i) {
        RawEdgeRecord rec;
        memcpy(&rec, &records[i], sizeof(RawEdgeRecord));
        if (rec.u >= vertex_count || rec.v >= vertex_count || isnan(rec.w)) {
            return -1;
        }
        arena->row_ptr[rec.u + 1u] += 1u;
    }

    for (uint32_t u = 0u; u < vertex_count; ++u) {
        arena->row_ptr[u + 1u] += arena->row_ptr[u];
    }

    memcpy(arena->scratch_ptr, arena->row_ptr, ((size_t)vertex_count + 1u) * sizeof(uint32_t));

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

/* Portable C11 scalar relaxation sweep */
static uint32_t relax_sweep_scalar(
    const uint32_t * restrict row_ptr,
    const uint32_t * restrict col_idx,
    const double   * restrict weights,
    double         * restrict dist,
    uint32_t                  n
) {
    uint32_t changed = 0u;

    for (uint32_t u = 0u; u < n; ++u) {
        const double du = dist[u];
        if (isinf(du) && du > 0.0) {
            continue;
        }

        const uint32_t start = row_ptr[u];
        const uint32_t end   = row_ptr[u + 1u];

        for (uint32_t e = start; e < end; ++e) {
            const uint32_t v        = col_idx[e];
            const double   cand     = du + weights[e];
            const double   old      = dist[v];
            const uint32_t improved = (cand < old) ? 1u : 0u;
            dist[v] = improved ? cand : old;
            changed |= improved;
        }
    }

    return changed;
}

#if TROPIX_HAS_X86_AVX2_DISPATCH
/* AVX2 4-wide f64 SIMD relaxation sweep with hazard-safe neighbor scatter */
__attribute__((target("avx2")))
static uint32_t relax_sweep_avx2(
    const uint32_t * restrict row_ptr,
    const uint32_t * restrict col_idx,
    const double   * restrict weights,
    double         * restrict dist,
    uint32_t                  n
) {
    uint32_t changed = 0u;

    for (uint32_t u = 0u; u < n; ++u) {
        const double du = dist[u];
        if (isinf(du) && du > 0.0) {
            continue;
        }

        const uint32_t start = row_ptr[u];
        const uint32_t end   = row_ptr[u + 1u];
        uint32_t       e     = start;

        if (end - start >= 4u) {
            const __m256d v_du = _mm256_set1_pd(du);

            for (; e + 4u <= end; e += 4u) {
                const __m128i v_idx  = _mm_loadu_si128((const __m128i *)(col_idx + e));
                const __m256d v_w    = _mm256_loadu_pd(weights + e);
                const __m256d v_cand = _mm256_add_pd(v_du, v_w);
                const __m256d v_old  = _mm256_i32gather_pd(dist, v_idx, 8);
                const __m256d v_cmp  = _mm256_cmp_pd(v_cand, v_old, _CMP_LT_OQ);
                const int     mask   = _mm256_movemask_pd(v_cmp);

                if (mask != 0) {
                    double cand_buf[4] __attribute__((aligned(32)));
                    _mm256_store_pd(cand_buf, v_cand);

                    if (mask & 1) {
                        uint32_t v0 = col_idx[e + 0u];
                        if (cand_buf[0] < dist[v0]) dist[v0] = cand_buf[0];
                    }
                    if (mask & 2) {
                        uint32_t v1 = col_idx[e + 1u];
                        if (cand_buf[1] < dist[v1]) dist[v1] = cand_buf[1];
                    }
                    if (mask & 4) {
                        uint32_t v2 = col_idx[e + 2u];
                        if (cand_buf[2] < dist[v2]) dist[v2] = cand_buf[2];
                    }
                    if (mask & 8) {
                        uint32_t v3 = col_idx[e + 3u];
                        if (cand_buf[3] < dist[v3]) dist[v3] = cand_buf[3];
                    }
                    changed = 1u;
                }
            }
        }

        for (; e < end; ++e) {
            const uint32_t v        = col_idx[e];
            const double   cand     = du + weights[e];
            const double   old      = dist[v];
            const uint32_t improved = (cand < old) ? 1u : 0u;
            dist[v] = improved ? cand : old;
            changed |= improved;
        }
    }

    return changed;
}
#endif

int topology_solve_tropical(TopologyArena *arena, uint32_t source_vertex) {
    if (!arena || source_vertex >= arena->vertex_count) {
        return -1;
    }

    const uint32_t n = arena->vertex_count;
    for (uint32_t v = 0u; v < n; ++v) {
        arena->dist[v] = INFINITY;
    }
    arena->dist[source_vertex] = 0.0;

#if TROPIX_HAS_X86_AVX2_DISPATCH
    const int use_avx2 = topology_cpu_has_avx2();
#endif

    for (uint32_t iter = 1u; iter <= n; ++iter) {
        uint32_t changed;
#if TROPIX_HAS_X86_AVX2_DISPATCH
        if (use_avx2) {
            changed = relax_sweep_avx2(arena->row_ptr, arena->col_idx, arena->weights, arena->dist, n);
        } else {
            changed = relax_sweep_scalar(arena->row_ptr, arena->col_idx, arena->weights, arena->dist, n);
        }
#else
        changed = relax_sweep_scalar(arena->row_ptr, arena->col_idx, arena->weights, arena->dist, n);
#endif

        if (changed == 0u) {
            return (int)iter;
        }
        if (iter == n) {
            return -1;
        }
    }

    return -1;
}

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
