#ifndef MINIGIT_INDEX_H
#define MINIGIT_INDEX_H

#include "common.h"
#include "hashtable.h"

typedef struct {
    char *path;
    char hash[MG_HASH_STR_SIZE];
    uint64_t size;
    uint64_t mtime;
} MgIndexEntry;

typedef struct {
    MgHashTable map; /* rel_path -> MgIndexEntry* */
} MgIndex;

bool mg_index_init(MgIndex *idx);
void mg_index_free(MgIndex *idx);
void mg_index_clear(MgIndex *idx);

MgStatus mg_index_load(MgIndex *idx, const char *repo_root);
MgStatus mg_index_save(const MgIndex *idx, const char *repo_root);

bool mg_index_set(MgIndex *idx, const char *rel_path, const char *hash,
                  uint64_t size, uint64_t mtime);
const MgIndexEntry *mg_index_get(const MgIndex *idx, const char *rel_path);
bool mg_index_remove(MgIndex *idx, const char *rel_path);

/* Returns array of pointers to entries sorted lexicographically by path (caller frees array, not entries) */
MgIndexEntry **mg_index_sorted_entries(const MgIndex *idx, size_t *count_out);

#endif /* MINIGIT_INDEX_H */
