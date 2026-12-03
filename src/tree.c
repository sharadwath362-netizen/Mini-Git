#include "tree.h"
#include "sha256.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct DirNode {
    char *name;
    bool is_blob;
    char hash[MG_HASH_STR_SIZE];
    struct DirNode **children;
    size_t child_count;
    size_t child_cap;
} DirNode;

static DirNode *dirnode_new(const char *name, bool is_blob) {
    DirNode *n = (DirNode *)calloc(1, sizeof(DirNode));
    if (!n) return NULL;
    n->name = mg_strdup(name ? name : "");
    if (!n->name) {
        free(n);
        return NULL;
    }
    n->is_blob = is_blob;
    return n;
}

static void dirnode_free(DirNode *n) {
    if (!n) return;
    for (size_t i = 0; i < n->child_count; i++) {
        dirnode_free(n->children[i]);
    }
    free(n->children);
    free(n->name);
    free(n);
}

static DirNode *dirnode_get_or_add_child(DirNode *parent, const char *name, bool is_blob) {
    for (size_t i = 0; i < parent->child_count; i++) {
        if (strcmp(parent->children[i]->name, name) == 0) {
            return parent->children[i];
        }
    }
    if (parent->child_count == parent->child_cap) {
        size_t new_cap = parent->child_cap ? parent->child_cap * 2 : 8;
        DirNode **p = (DirNode **)realloc(parent->children, new_cap * sizeof(DirNode *));
        if (!p) return NULL;
        parent->children = p;
        parent->child_cap = new_cap;
    }
    DirNode *child = dirnode_new(name, is_blob);
    if (!child) return NULL;
    parent->children[parent->child_count++] = child;
    return child;
}

static int cmp_dirnode_name(const void *a, const void *b) {
    const DirNode *da = *(const DirNode *const *)a;
    const DirNode *db = *(const DirNode *const *)b;
    return strcmp(da->name, db->name);
}

static MgStatus dirnode_write_merkle(const char *repo_root, DirNode *node) {
    if (node->is_blob) return MG_OK;

    if (node->child_count > 1) {
        qsort(node->children, node->child_count, sizeof(DirNode *), cmp_dirnode_name);
    }

    for (size_t i = 0; i < node->child_count; i++) {
        MgStatus st = dirnode_write_merkle(repo_root, node->children[i]);
        if (st != MG_OK) return st;
    }

    MgBuf buf;
    mg_buf_init(&buf);
    for (size_t i = 0; i < node->child_count; i++) {
        DirNode *c = node->children[i];
        const char *mode = c->is_blob ? "100644" : "040000";
        const char *type = c->is_blob ? "blob" : "tree";
        if (!mg_buf_appendf(&buf, "%s %s %s %s\n", mode, type, c->hash, c->name)) {
            mg_buf_free(&buf);
            return MG_ERR_NOMEM;
        }
    }

    MgStatus st = mg_store_write_object_mem(repo_root, MG_OBJ_TREE,
                                            buf.data ? buf.data : (const uint8_t *)"",
                                            buf.len, node->hash);
    mg_buf_free(&buf);
    return st;
}

MgStatus mg_tree_build_from_index(const char *repo_root, const MgIndex *idx,
                                  char root_hash_out[MG_HASH_STR_SIZE]) {
    DirNode *root = dirnode_new("", false);
    if (!root) return MG_ERR_NOMEM;

    size_t count = 0;
    MgIndexEntry **entries = mg_index_sorted_entries(idx, &count);

    for (size_t i = 0; i < count; i++) {
        const char *p = entries[i]->path;
        DirNode *cur = root;
        while (*p) {
            const char *slash = strchr(p, '/');
            if (!slash) {
                DirNode *leaf = dirnode_get_or_add_child(cur, p, true);
                if (!leaf) {
                    free(entries);
                    dirnode_free(root);
                    return MG_ERR_NOMEM;
                }
                memcpy(leaf->hash, entries[i]->hash, MG_HASH_STR_SIZE);
                break;
            } else {
                size_t seg_len = (size_t)(slash - p);
                char *seg = (char *)malloc(seg_len + 1);
                if (!seg) {
                    free(entries);
                    dirnode_free(root);
                    return MG_ERR_NOMEM;
                }
                memcpy(seg, p, seg_len);
                seg[seg_len] = '\0';
                DirNode *sub = dirnode_get_or_add_child(cur, seg, false);
                free(seg);
                if (!sub) {
                    free(entries);
                    dirnode_free(root);
                    return MG_ERR_NOMEM;
                }
                cur = sub;
                p = slash + 1;
            }
        }
    }
    free(entries);

    MgStatus st = dirnode_write_merkle(repo_root, root);
    if (st == MG_OK) {
        memcpy(root_hash_out, root->hash, MG_HASH_STR_SIZE);
    }
    dirnode_free(root);
    return st;
}

void mg_tree_entries_free(MgTreeEntry *entries, size_t count) {
    if (!entries) return;
    for (size_t i = 0; i < count; i++) {
        free(entries[i].name);
    }
    free(entries);
}

MgStatus mg_tree_read(const char *repo_root, const char *tree_hash,
                      MgTreeEntry **entries_out, size_t *count_out) {
    MgObjType t;
    uint8_t *data = NULL;
    size_t len = 0;
    MgStatus st = mg_store_read_object(repo_root, tree_hash, &t, &data, &len);
    if (st != MG_OK) return st;
    if (t != MG_OBJ_TREE) {
        free(data);
        return MG_ERR_CORRUPT;
    }

    size_t cap = 8;
    size_t count = 0;
    MgTreeEntry *arr = (MgTreeEntry *)calloc(cap, sizeof(MgTreeEntry));
    if (!arr) {
        free(data);
        return MG_ERR_NOMEM;
    }

    char *cur = (char *)data;
    while (*cur) {
        char *nl = strchr(cur, '\n');
        if (nl) *nl = '\0';
        if (*cur != '\0') {
            char *sp1 = strchr(cur, ' ');
            char *sp2 = sp1 ? strchr(sp1 + 1, ' ') : NULL;
            char *sp3 = sp2 ? strchr(sp2 + 1, ' ') : NULL;
            if (!sp1 || !sp2 || !sp3) {
                mg_tree_entries_free(arr, count);
                free(data);
                return MG_ERR_CORRUPT;
            }
            *sp1 = '\0';
            *sp2 = '\0';
            *sp3 = '\0';

            if (strlen(cur) >= sizeof(arr[0].mode) ||
                !mg_hex_is_valid_hash(sp2 + 1)) {
                mg_tree_entries_free(arr, count);
                free(data);
                return MG_ERR_CORRUPT;
            }

            MgObjType etype;
            if (!mg_obj_type_parse(sp1 + 1, &etype) ||
                (etype != MG_OBJ_BLOB && etype != MG_OBJ_TREE)) {
                mg_tree_entries_free(arr, count);
                free(data);
                return MG_ERR_CORRUPT;
            }

            if (count == cap) {
                cap *= 2;
                MgTreeEntry *tmp = (MgTreeEntry *)realloc(arr, cap * sizeof(MgTreeEntry));
                if (!tmp) {
                    mg_tree_entries_free(arr, count);
                    free(data);
                    return MG_ERR_NOMEM;
                }
                arr = tmp;
            }

            MgTreeEntry *e = &arr[count];
            memset(e, 0, sizeof(*e));
            strcpy(e->mode, cur);
            e->type = etype;
            memcpy(e->hash, sp2 + 1, MG_HASH_STR_SIZE);
            e->name = mg_strdup(sp3 + 1);
            if (!e->name) {
                mg_tree_entries_free(arr, count);
                free(data);
                return MG_ERR_NOMEM;
            }
            count++;
        }
        if (!nl) break;
        cur = nl + 1;
    }

    free(data);
    *entries_out = arr;
    *count_out = count;
    return MG_OK;
}

static MgStatus flatten_rec(const char *repo_root, const char *tree_hash,
                            const char *prefix, MgHashTable *flat_map_out) {
    MgTreeEntry *entries = NULL;
    size_t count = 0;
    MgStatus st = mg_tree_read(repo_root, tree_hash, &entries, &count);
    if (st != MG_OK) return st;

    for (size_t i = 0; i < count; i++) {
        char rel[MG_MAX_PATH];
        if (prefix[0] == '\0') {
            if (strlen(entries[i].name) >= sizeof(rel)) {
                mg_tree_entries_free(entries, count);
                return MG_ERR_INVALID_ARG;
            }
            strcpy(rel, entries[i].name);
        } else {
            if (!mg_path_join(rel, sizeof(rel), prefix, entries[i].name)) {
                mg_tree_entries_free(entries, count);
                return MG_ERR_INVALID_ARG;
            }
        }

        if (entries[i].type == MG_OBJ_BLOB) {
            char *hcopy = mg_strdup(entries[i].hash);
            if (!hcopy || !mg_ht_set(flat_map_out, rel, hcopy, NULL)) {
                free(hcopy);
                mg_tree_entries_free(entries, count);
                return MG_ERR_NOMEM;
            }
        } else if (entries[i].type == MG_OBJ_TREE) {
            st = flatten_rec(repo_root, entries[i].hash, rel, flat_map_out);
            if (st != MG_OK) {
                mg_tree_entries_free(entries, count);
                return st;
            }
        }
    }

    mg_tree_entries_free(entries, count);
    return MG_OK;
}

MgStatus mg_tree_flatten(const char *repo_root, const char *tree_hash,
                         MgHashTable *flat_map_out) {
    return flatten_rec(repo_root, tree_hash, "", flat_map_out);
}

MgStatus mg_tree_checkout(const char *repo_root, const char *target_tree_hash,
                          MgIndex *idx, bool force) {
    MgHashTable target_map;
    if (!mg_ht_init(&target_map, 64, free)) return MG_ERR_NOMEM;

    MgStatus st = mg_tree_flatten(repo_root, target_tree_hash, &target_map);
    if (st != MG_OK) {
        mg_ht_free(&target_map);
        return st;
    }

    /* Safety check: prevent overwriting dirty or untracked files unless forced */
    if (!force) {
        MgHTIter it;
        const char *path = NULL;
        void *val = NULL;

        /* Check tracked files that will be modified or deleted */
        mg_ht_iter_init(&it, &idx->map);
        while (mg_ht_iter_next(&it, &path, &val)) {
            MgIndexEntry *ie = (MgIndexEntry *)val;
            const char *target_hash = (const char *)mg_ht_get(&target_map, path);
            if (!target_hash || strcmp(target_hash, ie->hash) != 0) {
                char full[MG_MAX_PATH];
                if (!mg_path_join(full, sizeof(full), repo_root, path)) continue;
                if (mg_file_exists(full)) {
                    char cur_hash[MG_HASH_STR_SIZE];
                    uint64_t cur_sz = 0;
                    if (mg_sha256_hash_file_object(full, "blob", &cur_sz, cur_hash) == MG_OK) {
                        if (strcmp(cur_hash, ie->hash) != 0) {
                            mg_ht_free(&target_map);
                            return MG_ERR_DIRTY;
                        }
                    }
                }
            }
        }

        /* Check untracked files that would be overwritten by target_map */
        mg_ht_iter_init(&it, &target_map);
        while (mg_ht_iter_next(&it, &path, &val)) {
            if (!mg_index_get(idx, path)) {
                char full[MG_MAX_PATH];
                if (mg_path_join(full, sizeof(full), repo_root, path) && mg_file_exists(full)) {
                    mg_ht_free(&target_map);
                    return MG_ERR_DIRTY;
                }
            }
        }
    }

    /* 1. Remove tracked files absent in target_map */
    MgHTIter it;
    const char *path = NULL;
    void *val = NULL;
    mg_ht_iter_init(&it, &idx->map);
    while (mg_ht_iter_next(&it, &path, &val)) {
        if (!mg_ht_contains(&target_map, path)) {
            char full[MG_MAX_PATH];
            if (mg_path_join(full, sizeof(full), repo_root, path)) {
                mg_remove_file(full);
            }
        }
    }

    /* 2. Write files in target_map and rebuild index */
    MgIndex new_idx;
    if (!mg_index_init(&new_idx)) {
        mg_ht_free(&target_map);
        return MG_ERR_NOMEM;
    }

    mg_ht_iter_init(&it, &target_map);
    while (mg_ht_iter_next(&it, &path, &val)) {
        const char *target_hash = (const char *)val;
        char full[MG_MAX_PATH];
        if (!mg_path_join(full, sizeof(full), repo_root, path)) {
            mg_index_free(&new_idx);
            mg_ht_free(&target_map);
            return MG_ERR_INVALID_ARG;
        }

        const MgIndexEntry *old_ie = mg_index_get(idx, path);
        bool skip_write = false;
        if (!force && old_ie && strcmp(old_ie->hash, target_hash) == 0 && mg_file_exists(full)) {
            skip_write = true;
        }

        if (!skip_write) {
            st = mg_store_write_blob_to_file(repo_root, target_hash, full);
            if (st != MG_OK) {
                mg_index_free(&new_idx);
                mg_ht_free(&target_map);
                return st;
            }
        }

        uint64_t fsize = 0, mtime = 0;
        if (mg_file_stat(full, &fsize, &mtime, NULL) != MG_OK) {
            mg_index_free(&new_idx);
            mg_ht_free(&target_map);
            return MG_ERR_IO;
        }
        if (!mg_index_set(&new_idx, path, target_hash, fsize, mtime)) {
            mg_index_free(&new_idx);
            mg_ht_free(&target_map);
            return MG_ERR_NOMEM;
        }
    }

    st = mg_index_save(&new_idx, repo_root);
    if (st == MG_OK) {
        mg_index_free(idx);
        *idx = new_idx;
    } else {
        mg_index_free(&new_idx);
    }

    mg_ht_free(&target_map);
    return st;
}
