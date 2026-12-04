#ifndef TROPICAL_ENGINE_H
#define TROPICAL_ENGINE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t u;
    uint32_t v;
    double   w;
} RawEdgeRecord;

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

int    topology_cpu_has_avx2(void);
size_t topology_arena_required_bytes(uint32_t max_v, uint32_t max_e);
int    topology_arena_init(TopologyArena *arena, void *backing_mem, size_t backing_bytes, uint32_t max_v, uint32_t max_e);
int    topology_ingest_raw(TopologyArena *arena, const RawEdgeRecord *records, uint32_t record_count, uint32_t vertex_count);
int    topology_solve_tropical(TopologyArena *arena, uint32_t source_vertex);
int    topology_save_raw(const char *path, const RawEdgeRecord *records, uint32_t count);
int    topology_save_snapshot(const char *path, const TopologyArena *arena, const void *backing_mem);
int    topology_load_snapshot(const char *path, TopologyArena *arena, void *backing_mem, size_t backing_bytes);

#ifdef __cplusplus
}
#endif

#endif /* TROPICAL_ENGINE_H */
