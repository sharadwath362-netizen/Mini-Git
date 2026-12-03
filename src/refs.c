#include "refs.h"
#include "sha256.h"
#include "store.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void trim_trailing_ws(char *s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' ||
                       s[len - 1] == ' '  || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
}

bool mg_branch_name_is_valid(const char *name) {
    if (!name || !name[0]) return false;
    if (strcmp(name, "HEAD") == 0) return false;
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return false;
    for (const char *p = name; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (!(isalnum(c) || c == '-' || c == '_' || c == '.')) {
            return false;
        }
    }
    if (name[0] == '.' || name[0] == '-') return false;
    return true;
}

MgStatus mg_refs_read_head(const char *repo_root, bool *is_detached_out,
                           char *ref_or_hash_out, size_t out_size) {
    char head_path[MG_MAX_PATH];
    if (!mg_path_join(head_path, sizeof(head_path), repo_root, MINIGIT_HEAD_FILE)) {
        return MG_ERR_INVALID_ARG;
    }

    uint8_t *data = NULL;
    size_t len = 0;
    MgStatus st = mg_read_entire_file(head_path, &data, &len);
    if (st != MG_OK) return st;

    char *text = (char *)data;
    trim_trailing_ws(text);

    if (strncmp(text, "ref: ", 5) == 0) {
        const char *ref = text + 5;
        if (strlen(ref) >= out_size) {
            free(data);
            return MG_ERR_INVALID_ARG;
        }
        strcpy(ref_or_hash_out, ref);
        *is_detached_out = false;
    } else if (mg_hex_is_valid_hash(text)) {
        if (MG_HASH_STR_SIZE > out_size) {
            free(data);
            return MG_ERR_INVALID_ARG;
        }
        strcpy(ref_or_hash_out, text);
        *is_detached_out = true;
    } else {
        free(data);
        return MG_ERR_CORRUPT;
    }

    free(data);
    return MG_OK;
}

MgStatus mg_refs_read_branch(const char *repo_root, const char *branch_name,
                             char hash_out[MG_HASH_STR_SIZE]) {
    if (!mg_branch_name_is_valid(branch_name)) return MG_ERR_INVALID_ARG;
    char ref_path[MG_MAX_PATH];
    int n = snprintf(ref_path, sizeof(ref_path), "%s/%s/%s",
                     repo_root, MINIGIT_HEADS_DIR, branch_name);
    if (n < 0 || (size_t)n >= sizeof(ref_path)) return MG_ERR_INVALID_ARG;
    mg_path_normalize(ref_path);

    uint8_t *data = NULL;
    size_t len = 0;
    MgStatus st = mg_read_entire_file(ref_path, &data, &len);
    if (st != MG_OK) return st;

    char *text = (char *)data;
    trim_trailing_ws(text);
    if (!mg_hex_is_valid_hash(text)) {
        free(data);
        return MG_ERR_CORRUPT;
    }
    memcpy(hash_out, text, MG_HASH_STR_SIZE);
    free(data);
    return MG_OK;
}

MgStatus mg_refs_write_branch(const char *repo_root, const char *branch_name,
                              const char *commit_hash) {
    if (!mg_branch_name_is_valid(branch_name) || !mg_hex_is_valid_hash(commit_hash)) {
        return MG_ERR_INVALID_ARG;
    }
    char ref_path[MG_MAX_PATH];
    int n = snprintf(ref_path, sizeof(ref_path), "%s/%s/%s",
                     repo_root, MINIGIT_HEADS_DIR, branch_name);
    if (n < 0 || (size_t)n >= sizeof(ref_path)) return MG_ERR_INVALID_ARG;
    mg_path_normalize(ref_path);

    char content[MG_HASH_STR_SIZE + 2];
    snprintf(content, sizeof(content), "%s\n", commit_hash);
    return mg_write_file_atomic(ref_path, content, strlen(content));
}

MgStatus mg_refs_delete_branch(const char *repo_root, const char *branch_name) {
    if (!mg_branch_name_is_valid(branch_name)) return MG_ERR_INVALID_ARG;
    char ref_path[MG_MAX_PATH];
    int n = snprintf(ref_path, sizeof(ref_path), "%s/%s/%s",
                     repo_root, MINIGIT_HEADS_DIR, branch_name);
    if (n < 0 || (size_t)n >= sizeof(ref_path)) return MG_ERR_INVALID_ARG;
    mg_path_normalize(ref_path);
    return mg_remove_file(ref_path);
}

MgStatus mg_refs_set_head_sym(const char *repo_root, const char *branch_name) {
    if (!mg_branch_name_is_valid(branch_name)) return MG_ERR_INVALID_ARG;
    char head_path[MG_MAX_PATH];
    if (!mg_path_join(head_path, sizeof(head_path), repo_root, MINIGIT_HEAD_FILE)) {
        return MG_ERR_INVALID_ARG;
    }
    char content[256];
    snprintf(content, sizeof(content), "ref: refs/heads/%s\n", branch_name);
    return mg_write_file_atomic(head_path, content, strlen(content));
}

MgStatus mg_refs_set_head_detached(const char *repo_root, const char *commit_hash) {
    if (!mg_hex_is_valid_hash(commit_hash)) return MG_ERR_INVALID_ARG;
    char head_path[MG_MAX_PATH];
    if (!mg_path_join(head_path, sizeof(head_path), repo_root, MINIGIT_HEAD_FILE)) {
        return MG_ERR_INVALID_ARG;
    }
    char content[MG_HASH_STR_SIZE + 2];
    snprintf(content, sizeof(content), "%s\n", commit_hash);
    return mg_write_file_atomic(head_path, content, strlen(content));
}

MgStatus mg_refs_resolve_head(const char *repo_root,
                              char commit_hash_out[MG_HASH_STR_SIZE],
                              bool *has_commit_out) {
    bool detached = false;
    char ref_or_hash[MG_MAX_PATH];
    MgStatus st = mg_refs_read_head(repo_root, &detached, ref_or_hash, sizeof(ref_or_hash));
    if (st != MG_OK) return st;

    if (detached) {
        memcpy(commit_hash_out, ref_or_hash, MG_HASH_STR_SIZE);
        *has_commit_out = true;
        return MG_OK;
    }

    const char *prefix = "refs/heads/";
    if (strncmp(ref_or_hash, prefix, strlen(prefix)) != 0) {
        return MG_ERR_CORRUPT;
    }
    const char *branch = ref_or_hash + strlen(prefix);
    st = mg_refs_read_branch(repo_root, branch, commit_hash_out);
    if (st == MG_ERR_NOT_FOUND) {
        commit_hash_out[0] = '\0';
        *has_commit_out = false;
        return MG_OK;
    }
    if (st == MG_OK) {
        *has_commit_out = true;
    }
    return st;
}

MgStatus mg_refs_advance_head(const char *repo_root, const char *new_commit_hash) {
    bool detached = false;
    char ref_or_hash[MG_MAX_PATH];
    MgStatus st = mg_refs_read_head(repo_root, &detached, ref_or_hash, sizeof(ref_or_hash));
    if (st != MG_OK) return st;

    if (detached) {
        return mg_refs_set_head_detached(repo_root, new_commit_hash);
    }

    const char *prefix = "refs/heads/";
    if (strncmp(ref_or_hash, prefix, strlen(prefix)) != 0) return MG_ERR_CORRUPT;
    return mg_refs_write_branch(repo_root, ref_or_hash + strlen(prefix), new_commit_hash);
}

static int cmp_branch_info(const void *a, const void *b) {
    const MgBranchInfo *ba = (const MgBranchInfo *)a;
    const MgBranchInfo *bb = (const MgBranchInfo *)b;
    return strcmp(ba->name, bb->name);
}

MgStatus mg_refs_list_branches(const char *repo_root, MgBranchInfo **branches_out, size_t *count_out) {
    *branches_out = NULL;
    *count_out = 0;

    bool detached = false;
    char head_ref[MG_MAX_PATH] = {0};
    const char *current_branch = NULL;
    if (mg_refs_read_head(repo_root, &detached, head_ref, sizeof(head_ref)) == MG_OK && !detached) {
        const char *prefix = "refs/heads/";
        if (strncmp(head_ref, prefix, strlen(prefix)) == 0) {
            current_branch = head_ref + strlen(prefix);
        }
    }

    char heads_dir[MG_MAX_PATH];
    if (!mg_path_join(heads_dir, sizeof(heads_dir), repo_root, MINIGIT_HEADS_DIR)) {
        return MG_ERR_INVALID_ARG;
    }
    if (!mg_dir_exists(heads_dir)) return MG_OK;

    DIR *d = opendir(heads_dir);
    if (!d) return MG_ERR_IO;

    size_t cap = 8;
    size_t count = 0;
    MgBranchInfo *arr = (MgBranchInfo *)calloc(cap, sizeof(MgBranchInfo));
    if (!arr) {
        closedir(d);
        return MG_ERR_NOMEM;
    }

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char hash[MG_HASH_STR_SIZE];
        if (mg_refs_read_branch(repo_root, ent->d_name, hash) != MG_OK) continue;

        if (count == cap) {
            cap *= 2;
            MgBranchInfo *tmp = (MgBranchInfo *)realloc(arr, cap * sizeof(MgBranchInfo));
            if (!tmp) {
                mg_refs_free_branches(arr, count);
                closedir(d);
                return MG_ERR_NOMEM;
            }
            arr = tmp;
        }
        arr[count].name = mg_strdup(ent->d_name);
        memcpy(arr[count].commit_hash, hash, MG_HASH_STR_SIZE);
        arr[count].is_current = (current_branch && strcmp(current_branch, ent->d_name) == 0);
        count++;
    }
    closedir(d);

    if (count > 1) {
        qsort(arr, count, sizeof(MgBranchInfo), cmp_branch_info);
    }
    *branches_out = arr;
    *count_out = count;
    return MG_OK;
}

void mg_refs_free_branches(MgBranchInfo *branches, size_t count) {
    if (!branches) return;
    for (size_t i = 0; i < count; i++) {
        free(branches[i].name);
    }
    free(branches);
}

MgStatus mg_refs_resolve_target(const char *repo_root, const char *target,
                                char commit_hash_out[MG_HASH_STR_SIZE],
                                bool *is_branch_out) {
    if (is_branch_out) *is_branch_out = false;
    if (!target || !target[0]) return MG_ERR_INVALID_ARG;

    if (strcmp(target, "HEAD") == 0) {
        bool has_commit = false;
        MgStatus st = mg_refs_resolve_head(repo_root, commit_hash_out, &has_commit);
        if (st != MG_OK) return st;
        return has_commit ? MG_OK : MG_ERR_NOT_FOUND;
    }

    /* 1. Try branch name */
    if (mg_branch_name_is_valid(target)) {
        if (mg_refs_read_branch(repo_root, target, commit_hash_out) == MG_OK) {
            if (is_branch_out) *is_branch_out = true;
            return MG_OK;
        }
    }

    /* 2. Try full 64-hex commit hash */
    if (mg_hex_is_valid_hash(target)) {
        MgObjType t;
        if (mg_store_stat_object(repo_root, target, &t, NULL) == MG_OK && t == MG_OBJ_COMMIT) {
            memcpy(commit_hash_out, target, MG_HASH_STR_SIZE);
            return MG_OK;
        }
        return MG_ERR_NOT_FOUND;
    }

    /* 3. Try unique >=4-char hex prefix */
    size_t tlen = strlen(target);
    if (tlen >= 4 && tlen < MG_HASH_HEX_LEN) {
        bool all_hex = true;
        for (size_t i = 0; i < tlen; i++) {
            char c = target[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
                all_hex = false;
                break;
            }
        }
        if (all_hex) {
            MgStrList objs;
            mg_strlist_init(&objs);
            if (mg_store_list_objects(repo_root, &objs) == MG_OK) {
                int matches = 0;
                char matched[MG_HASH_STR_SIZE] = {0};
                for (size_t i = 0; i < objs.count; i++) {
                    if (strncmp(objs.items[i], target, tlen) == 0) {
                        MgObjType t;
                        if (mg_store_stat_object(repo_root, objs.items[i], &t, NULL) == MG_OK &&
                            t == MG_OBJ_COMMIT) {
                            memcpy(matched, objs.items[i], MG_HASH_STR_SIZE);
                            matches++;
                        }
                    }
                }
                mg_strlist_free(&objs);
                if (matches == 1) {
                    memcpy(commit_hash_out, matched, MG_HASH_STR_SIZE);
                    return MG_OK;
                }
            } else {
                mg_strlist_free(&objs);
            }
        }
    }

    return MG_ERR_NOT_FOUND;
}
