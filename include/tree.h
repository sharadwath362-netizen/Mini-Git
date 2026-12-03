#ifndef MINIGIT_TREE_H
#define MINIGIT_TREE_H

#include "common.h"
#include "hashtable.h"
#include "index.h"
#include "store.h"

typedef struct {
    char mode[8];                    /* "100644" or "040000" */
    MgObjType type;                  /* MG_OBJ_BLOB or MG_OBJ_TREE */
    char hash[MG_HASH_STR_SIZE];
    char *name;
} MgTreeEntry;

void mg_tree_entries_free(MgTreeEntry *entries, size_t count);

/* Build Merkle Tree from current staging index and persist tree objects. */
MgStatus mg_tree_build_from_index(const char *repo_root, const MgIndex *idx,
                                  char root_hash_out[MG_HASH_STR_SIZE]);

/* Read and parse a single tree object. */
MgStatus mg_tree_read(const char *repo_root, const char *tree_hash,
                      MgTreeEntry **entries_out, size_t *count_out);

/* Recursively flatten a Merkle tree into a HashTable: rel_path -> strdup(blob_hash).
 * Caller initializes flat_map_out with value_free = free. */
MgStatus mg_tree_flatten(const char *repo_root, const char *tree_hash,
                         MgHashTable *flat_map_out);

/* Restore working tree and index to match target_tree_hash.
 * If !force, returns MG_ERR_DIRTY if uncommitted changes would be overwritten. */
MgStatus mg_tree_checkout(const char *repo_root, const char *target_tree_hash,
                          MgIndex *idx, bool force);

#endif /* MINIGIT_TREE_H */
