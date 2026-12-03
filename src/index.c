#include "index.h"
#include "sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void index_entry_free(void *ptr) {
    MgIndexEntry *e = (MgIndexEntry *)ptr;
    if (!e) return;
    free(e->path);
    free(e);
}

bool mg_index_init(MgIndex *idx) {
    return mg_ht_init(&idx->map, 64, index_entry_free);
}

void mg_index_free(MgIndex *idx) {
    mg_ht_free(&idx->map);
}

void mg_index_clear(MgIndex *idx) {
    mg_ht_clear(&idx->map);
}

bool mg_index_set(MgIndex *idx, const char *rel_path, const char *hash,
                  uint64_t size, uint64_t mtime) {
    if (!rel_path || !mg_hex_is_valid_hash(hash)) return false;
    MgIndexEntry *e = (MgIndexEntry *)malloc(sizeof(MgIndexEntry));
    if (!e) return false;
    e->path = mg_strdup(rel_path);
    if (!e->path) {
        free(e);
        return false;
    }
    memcpy(e->hash, hash, MG_HASH_STR_SIZE);
    e->size = size;
    e->mtime = mtime;

    if (!mg_ht_set(&idx->map, rel_path, e, NULL)) {
        index_entry_free(e);
        return false;
    }
    return true;
}

const MgIndexEntry *mg_index_get(const MgIndex *idx, const char *rel_path) {
    return (const MgIndexEntry *)mg_ht_get(&idx->map, rel_path);
}

bool mg_index_remove(MgIndex *idx, const char *rel_path) {
    return mg_ht_remove(&idx->map, rel_path);
}

static int cmp_entry_path(const void *a, const void *b) {
    const MgIndexEntry *ea = *(const MgIndexEntry *const *)a;
    const MgIndexEntry *eb = *(const MgIndexEntry *const *)b;
    return strcmp(ea->path, eb->path);
}

MgIndexEntry **mg_index_sorted_entries(const MgIndex *idx, size_t *count_out) {
    size_t n = idx->map.count;
    *count_out = n;
    if (n == 0) return NULL;

    MgIndexEntry **arr = (MgIndexEntry **)malloc(n * sizeof(MgIndexEntry *));
    if (!arr) {
        *count_out = 0;
        return NULL;
    }

    MgHTIter it;
    mg_ht_iter_init(&it, &idx->map);
    const char *k = NULL;
    void *v = NULL;
    size_t i = 0;
    while (mg_ht_iter_next(&it, &k, &v) && i < n) {
        arr[i++] = (MgIndexEntry *)v;
    }
    qsort(arr, i, sizeof(MgIndexEntry *), cmp_entry_path);
    *count_out = i;
    return arr;
}

MgStatus mg_index_load(MgIndex *idx, const char *repo_root) {
    mg_index_clear(idx);
    char index_path[MG_MAX_PATH];
    if (!mg_path_join(index_path, sizeof(index_path), repo_root, MINIGIT_INDEX_FILE)) {
        return MG_ERR_INVALID_ARG;
    }
    if (!mg_file_exists(index_path)) {
        return MG_OK;
    }

    uint8_t *data = NULL;
    size_t len = 0;
    MgStatus st = mg_read_entire_file(index_path, &data, &len);
    if (st != MG_OK) return st;

    char *cur = (char *)data;
    char *nl = strchr(cur, '\n');
    if (!nl) {
        if (len == 0) {
            free(data);
            return MG_OK;
        }
        free(data);
        return MG_ERR_CORRUPT;
    }
    *nl = '\0';
    if (strncmp(cur, "MINIGIT_INDEX_V1 ", 17) != 0) {
        free(data);
        return MG_ERR_CORRUPT;
    }
    cur = nl + 1;

    while (*cur) {
        nl = strchr(cur, '\n');
        if (nl) *nl = '\0';
        if (*cur != '\0') {
            /* Format: <64-hex> <size> <mtime> <path> */
            char *sp1 = strchr(cur, ' ');
            char *sp2 = sp1 ? strchr(sp1 + 1, ' ') : NULL;
            char *sp3 = sp2 ? strchr(sp2 + 1, ' ') : NULL;
            if (!sp1 || !sp2 || !sp3) {
                free(data);
                return MG_ERR_CORRUPT;
            }
            *sp1 = '\0';
            *sp2 = '\0';
            *sp3 = '\0';

            const char *hash = cur;
            unsigned long long fsize = strtoull(sp1 + 1, NULL, 10);
            unsigned long long mtime = strtoull(sp2 + 1, NULL, 10);
            const char *path = sp3 + 1;

            if (!mg_hex_is_valid_hash(hash) || !mg_path_is_safe_rel(path)) {
                free(data);
                return MG_ERR_CORRUPT;
            }
            if (!mg_index_set(idx, path, hash, (uint64_t)fsize, (uint64_t)mtime)) {
                free(data);
                return MG_ERR_NOMEM;
            }
        }
        if (!nl) break;
        cur = nl + 1;
    }

    free(data);
    return MG_OK;
}

MgStatus mg_index_save(const MgIndex *idx, const char *repo_root) {
    char index_path[MG_MAX_PATH];
    if (!mg_path_join(index_path, sizeof(index_path), repo_root, MINIGIT_INDEX_FILE)) {
        return MG_ERR_INVALID_ARG;
    }

    size_t count = 0;
    MgIndexEntry **entries = mg_index_sorted_entries(idx, &count);

    MgBuf buf;
    mg_buf_init(&buf);
    if (!mg_buf_appendf(&buf, "MINIGIT_INDEX_V1 %" PRIu64 "\n", (uint64_t)count)) {
        free(entries);
        mg_buf_free(&buf);
        return MG_ERR_NOMEM;
    }

    for (size_t i = 0; i < count; i++) {
        MgIndexEntry *e = entries[i];
        if (!mg_buf_appendf(&buf, "%s %" PRIu64 " %" PRIu64 " %s\n",
                            e->hash,
                            (uint64_t)e->size,
                            (uint64_t)e->mtime,
                            e->path)) {
            free(entries);
            mg_buf_free(&buf);
            return MG_ERR_NOMEM;
        }
    }
    free(entries);

    MgStatus st = mg_write_file_atomic(index_path, buf.data, buf.len);
    mg_buf_free(&buf);
    return st;
}
