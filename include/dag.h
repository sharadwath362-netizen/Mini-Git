#ifndef MINIGIT_DAG_H
#define MINIGIT_DAG_H

#include "common.h"
#include "hashtable.h"

typedef struct {
    char hash[MG_HASH_STR_SIZE];
    char tree_hash[MG_HASH_STR_SIZE];
    char parents[2][MG_HASH_STR_SIZE];
    int parent_count;
    int64_t timestamp;
    char *author;
    char *message;
} MgCommit;

typedef struct {
    MgHashTable nodes; /* hash -> MgCommit* */
} MgCommitDAG;

void mg_commit_free_fields(MgCommit *c);
void mg_commit_free(MgCommit *c);

MgStatus mg_commit_write(const char *repo_root,
                         const char *tree_hash,
                         const char parents[2][MG_HASH_STR_SIZE],
                         int parent_count,
                         const char *author,
                         const char *message,
                         int64_t timestamp,
                         char hash_out[MG_HASH_STR_SIZE]);

MgStatus mg_commit_read(const char *repo_root, const char *hash, MgCommit **commit_out);

bool mg_dag_init(MgCommitDAG *dag);
void mg_dag_free(MgCommitDAG *dag);

/* Load all commit objects present in .minigit/objects */
MgStatus mg_dag_load_all(MgCommitDAG *dag, const char *repo_root);

const MgCommit *mg_dag_get(const MgCommitDAG *dag, const char *hash);

/* Check if ancestor_hash is an ancestor of descendant_hash (inclusive) */
bool mg_dag_is_ancestor(const MgCommitDAG *dag, const char *ancestor_hash, const char *descendant_hash);

/* Find Lowest Common Ancestor (merge base) of commit_a and commit_b using BFS */
MgStatus mg_dag_find_lca(const MgCommitDAG *dag, const char *commit_a, const char *commit_b,
                         char lca_out[MG_HASH_STR_SIZE]);

/* Collect reachable commits from start_hash sorted newest-first.
 * Caller frees the array (not the MgCommit* elements, which belong to dag). */
MgStatus mg_dag_log(const MgCommitDAG *dag, const char *start_hash,
                    const MgCommit ***commits_out, size_t *count_out);

#endif /* MINIGIT_DAG_H */
