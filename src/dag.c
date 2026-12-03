#include "dag.h"
#include "sha256.h"
#include "store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void mg_commit_free_fields(MgCommit *c) {
    if (!c) return;
    free(c->author);
    free(c->message);
    c->author = NULL;
    c->message = NULL;
}

void mg_commit_free(MgCommit *c) {
    if (!c) return;
    mg_commit_free_fields(c);
    free(c);
}

static void dag_node_free(void *ptr) {
    mg_commit_free((MgCommit *)ptr);
}

MgStatus mg_commit_write(const char *repo_root,
                         const char *tree_hash,
                         const char parents[2][MG_HASH_STR_SIZE],
                         int parent_count,
                         const char *author,
                         const char *message,
                         int64_t timestamp,
                         char hash_out[MG_HASH_STR_SIZE]) {
    if (!mg_hex_is_valid_hash(tree_hash) || parent_count < 0 || parent_count > 2) {
        return MG_ERR_INVALID_ARG;
    }
    if (timestamp <= 0) timestamp = (int64_t)time(NULL);
    const char *auth = (author && author[0]) ? author : "MiniGit User";
    const char *msg = message ? message : "";

    MgBuf buf;
    mg_buf_init(&buf);
    if (!mg_buf_appendf(&buf, "tree %s\n", tree_hash)) {
        mg_buf_free(&buf);
        return MG_ERR_NOMEM;
    }
    for (int i = 0; i < parent_count; i++) {
        if (!mg_hex_is_valid_hash(parents[i])) {
            mg_buf_free(&buf);
            return MG_ERR_INVALID_ARG;
        }
        if (!mg_buf_appendf(&buf, "parent %s\n", parents[i])) {
            mg_buf_free(&buf);
            return MG_ERR_NOMEM;
        }
    }
    if (!mg_buf_appendf(&buf, "timestamp %" PRId64 "\nauthor %s\n\n%s",
                        (int64_t)timestamp, auth, msg)) {
        mg_buf_free(&buf);
        return MG_ERR_NOMEM;
    }

    MgStatus st = mg_store_write_object_mem(repo_root, MG_OBJ_COMMIT, buf.data, buf.len, hash_out);
    mg_buf_free(&buf);
    return st;
}

MgStatus mg_commit_read(const char *repo_root, const char *hash, MgCommit **commit_out) {
    MgObjType type;
    uint8_t *data = NULL;
    size_t len = 0;
    MgStatus st = mg_store_read_object(repo_root, hash, &type, &data, &len);
    if (st != MG_OK) return st;
    if (type != MG_OBJ_COMMIT) {
        free(data);
        return MG_ERR_CORRUPT;
    }

    MgCommit *c = (MgCommit *)calloc(1, sizeof(MgCommit));
    if (!c) {
        free(data);
        return MG_ERR_NOMEM;
    }
    memcpy(c->hash, hash, MG_HASH_STR_SIZE);

    char *text = (char *)data;
    char *body = strstr(text, "\n\n");
    if (body) {
        *body = '\0';
        c->message = mg_strdup(body + 2);
    } else {
        c->message = mg_strdup("");
    }
    if (!c->message) {
        mg_commit_free(c);
        free(data);
        return MG_ERR_NOMEM;
    }

    char *cur = text;
    while (*cur) {
        char *nl = strchr(cur, '\n');
        if (nl) *nl = '\0';
        if (strncmp(cur, "tree ", 5) == 0) {
            if (!mg_hex_is_valid_hash(cur + 5)) {
                mg_commit_free(c);
                free(data);
                return MG_ERR_CORRUPT;
            }
            memcpy(c->tree_hash, cur + 5, MG_HASH_STR_SIZE);
        } else if (strncmp(cur, "parent ", 7) == 0) {
            if (c->parent_count >= 2 || !mg_hex_is_valid_hash(cur + 7)) {
                mg_commit_free(c);
                free(data);
                return MG_ERR_CORRUPT;
            }
            memcpy(c->parents[c->parent_count++], cur + 7, MG_HASH_STR_SIZE);
        } else if (strncmp(cur, "timestamp ", 10) == 0) {
            c->timestamp = (int64_t)strtoll(cur + 10, NULL, 10);
        } else if (strncmp(cur, "author ", 7) == 0) {
            free(c->author);
            c->author = mg_strdup(cur + 7);
        }
        if (!nl) break;
        cur = nl + 1;
    }

    if (!c->author) c->author = mg_strdup("Unknown");
    free(data);

    if (!mg_hex_is_valid_hash(c->tree_hash) || !c->author) {
        mg_commit_free(c);
        return MG_ERR_CORRUPT;
    }

    *commit_out = c;
    return MG_OK;
}

bool mg_dag_init(MgCommitDAG *dag) {
    return mg_ht_init(&dag->nodes, 64, dag_node_free);
}

void mg_dag_free(MgCommitDAG *dag) {
    mg_ht_free(&dag->nodes);
}

MgStatus mg_dag_load_all(MgCommitDAG *dag, const char *repo_root) {
    mg_ht_clear(&dag->nodes);
    MgStrList hashes;
    mg_strlist_init(&hashes);
    MgStatus st = mg_store_list_objects(repo_root, &hashes);
    if (st != MG_OK) {
        mg_strlist_free(&hashes);
        return st;
    }

    for (size_t i = 0; i < hashes.count; i++) {
        MgObjType t;
        if (mg_store_stat_object(repo_root, hashes.items[i], &t, NULL) == MG_OK && t == MG_OBJ_COMMIT) {
            MgCommit *c = NULL;
            if (mg_commit_read(repo_root, hashes.items[i], &c) == MG_OK) {
                if (!mg_ht_set(&dag->nodes, c->hash, c, NULL)) {
                    mg_commit_free(c);
                    mg_strlist_free(&hashes);
                    return MG_ERR_NOMEM;
                }
            }
        }
    }

    mg_strlist_free(&hashes);
    return MG_OK;
}

const MgCommit *mg_dag_get(const MgCommitDAG *dag, const char *hash) {
    return (const MgCommit *)mg_ht_get(&dag->nodes, hash);
}

/* BFS helper: computes shortest distance from start_hash to every reachable ancestor.
 * Stores heap-allocated int* distances in dist_map (value_free = free). */
static MgStatus bfs_ancestors(const MgCommitDAG *dag, const char *start_hash, MgHashTable *dist_map) {
    if (!mg_dag_get(dag, start_hash)) return MG_ERR_NOT_FOUND;

    MgStrList queue;
    mg_strlist_init(&queue);

    int *d0 = (int *)malloc(sizeof(int));
    if (!d0) {
        mg_strlist_free(&queue);
        return MG_ERR_NOMEM;
    }
    *d0 = 0;
    if (!mg_ht_set(dist_map, start_hash, d0, NULL) || !mg_strlist_push(&queue, start_hash)) {
        mg_strlist_free(&queue);
        return MG_ERR_NOMEM;
    }

    size_t head = 0;
    while (head < queue.count) {
        const char *cur_hash = queue.items[head++];
        const int *cur_dist = (const int *)mg_ht_get(dist_map, cur_hash);
        const MgCommit *c = mg_dag_get(dag, cur_hash);
        if (!c || !cur_dist) continue;

        for (int i = 0; i < c->parent_count; i++) {
            const char *ph = c->parents[i];
            if (!mg_ht_contains(dist_map, ph) && mg_dag_get(dag, ph)) {
                int *pd = (int *)malloc(sizeof(int));
                if (!pd) {
                    mg_strlist_free(&queue);
                    return MG_ERR_NOMEM;
                }
                *pd = *cur_dist + 1;
                if (!mg_ht_set(dist_map, ph, pd, NULL) || !mg_strlist_push(&queue, ph)) {
                    mg_strlist_free(&queue);
                    return MG_ERR_NOMEM;
                }
            }
        }
    }

    mg_strlist_free(&queue);
    return MG_OK;
}

bool mg_dag_is_ancestor(const MgCommitDAG *dag, const char *ancestor_hash, const char *descendant_hash) {
    if (!ancestor_hash || !descendant_hash) return false;
    if (strcmp(ancestor_hash, descendant_hash) == 0) return true;
    MgHashTable dist;
    if (!mg_ht_init(&dist, 64, free)) return false;
    bool res = false;
    if (bfs_ancestors(dag, descendant_hash, &dist) == MG_OK) {
        res = mg_ht_contains(&dist, ancestor_hash);
    }
    mg_ht_free(&dist);
    return res;
}

MgStatus mg_dag_find_lca(const MgCommitDAG *dag, const char *commit_a, const char *commit_b,
                         char lca_out[MG_HASH_STR_SIZE]) {
    if (!commit_a || !commit_b) return MG_ERR_INVALID_ARG;
    if (strcmp(commit_a, commit_b) == 0) {
        if (!mg_dag_get(dag, commit_a)) return MG_ERR_NOT_FOUND;
        memcpy(lca_out, commit_a, MG_HASH_STR_SIZE);
        return MG_OK;
    }

    MgHashTable distA, distB;
    if (!mg_ht_init(&distA, 64, free)) return MG_ERR_NOMEM;
    if (!mg_ht_init(&distB, 64, free)) {
        mg_ht_free(&distA);
        return MG_ERR_NOMEM;
    }

    MgStatus st = bfs_ancestors(dag, commit_a, &distA);
    if (st != MG_OK) {
        mg_ht_free(&distA);
        mg_ht_free(&distB);
        return st;
    }
    st = bfs_ancestors(dag, commit_b, &distB);
    if (st != MG_OK) {
        mg_ht_free(&distA);
        mg_ht_free(&distB);
        return st;
    }

    /* Collect all common ancestors */
    MgStrList common;
    mg_strlist_init(&common);
    MgHTIter it;
    mg_ht_iter_init(&it, &distA);
    const char *k = NULL;
    void *v = NULL;
    while (mg_ht_iter_next(&it, &k, &v)) {
        if (mg_ht_contains(&distB, k)) {
            mg_strlist_push(&common, k);
        }
    }

    if (common.count == 0) {
        mg_strlist_free(&common);
        mg_ht_free(&distA);
        mg_ht_free(&distB);
        return MG_ERR_NOT_FOUND;
    }

    /* Pick a lowest common ancestor: one not an ancestor of any other common ancestor,
     * minimizing distA + distB. */
    const char *best = NULL;
    int best_score = 0;

    for (size_t i = 0; i < common.count; i++) {
        const char *cand = common.items[i];
        bool is_strict_anc_of_other = false;
        for (size_t j = 0; j < common.count; j++) {
            if (i == j) continue;
            if (mg_dag_is_ancestor(dag, cand, common.items[j])) {
                is_strict_anc_of_other = true;
                break;
            }
        }
        if (is_strict_anc_of_other) continue;

        int da = *(const int *)mg_ht_get(&distA, cand);
        int db = *(const int *)mg_ht_get(&distB, cand);
        int score = da + db;
        if (!best || score < best_score || (score == best_score && strcmp(cand, best) < 0)) {
            best = cand;
            best_score = score;
        }
    }

    if (!best) best = common.items[0];
    memcpy(lca_out, best, MG_HASH_STR_SIZE);

    mg_strlist_free(&common);
    mg_ht_free(&distA);
    mg_ht_free(&distB);
    return MG_OK;
}

static int cmp_commit_desc(const void *a, const void *b) {
    const MgCommit *ca = *(const MgCommit *const *)a;
    const MgCommit *cb = *(const MgCommit *const *)b;
    if (cb->timestamp > ca->timestamp) return 1;
    if (cb->timestamp < ca->timestamp) return -1;
    return strcmp(ca->hash, cb->hash);
}

MgStatus mg_dag_log(const MgCommitDAG *dag, const char *start_hash,
                    const MgCommit ***commits_out, size_t *count_out) {
    *commits_out = NULL;
    *count_out = 0;
    if (!start_hash || !start_hash[0]) return MG_OK;

    MgHashTable dist;
    if (!mg_ht_init(&dist, 64, free)) return MG_ERR_NOMEM;

    MgStatus st = bfs_ancestors(dag, start_hash, &dist);
    if (st != MG_OK) {
        mg_ht_free(&dist);
        return st;
    }

    size_t n = dist.count;
    if (n == 0) {
        mg_ht_free(&dist);
        return MG_OK;
    }

    const MgCommit **arr = (const MgCommit **)malloc(n * sizeof(MgCommit *));
    if (!arr) {
        mg_ht_free(&dist);
        return MG_ERR_NOMEM;
    }

    MgHTIter it;
    mg_ht_iter_init(&it, &dist);
    const char *k = NULL;
    void *v = NULL;
    size_t idx = 0;
    while (mg_ht_iter_next(&it, &k, &v) && idx < n) {
        const MgCommit *c = mg_dag_get(dag, k);
        if (c) arr[idx++] = c;
    }

    qsort(arr, idx, sizeof(MgCommit *), cmp_commit_desc);
    mg_ht_free(&dist);

    *commits_out = arr;
    *count_out = idx;
    return MG_OK;
}
