#include "commands.h"
#include "dag.h"
#include "hashtable.h"
#include "index.h"
#include "refs.h"
#include "sha256.h"
#include "store.h"
#include "tree.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

void mg_cmd_result_init(MgCmdResult *res, const char *cmd) {
    memset(res, 0, sizeof(*res));
    res->status = MG_OK;
    if (cmd) snprintf(res->command, sizeof(res->command), "%s", cmd);
    mg_strlist_init(&res->conflicts);
}

void mg_cmd_result_free(MgCmdResult *res) {
    mg_strlist_free(&res->conflicts);
}

void mg_repo_status_init(MgRepoStatus *st) {
    mg_strlist_init(&st->staged_added);
    mg_strlist_init(&st->staged_modified);
    mg_strlist_init(&st->staged_deleted);
    mg_strlist_init(&st->modified);
    mg_strlist_init(&st->deleted);
    mg_strlist_init(&st->untracked);
}

void mg_repo_status_free(MgRepoStatus *st) {
    mg_strlist_free(&st->staged_added);
    mg_strlist_free(&st->staged_modified);
    mg_strlist_free(&st->staged_deleted);
    mg_strlist_free(&st->modified);
    mg_strlist_free(&st->deleted);
    mg_strlist_free(&st->untracked);
}

MgStatus mg_compute_status(const char *repo_root, MgRepoStatus *out) {
    mg_repo_status_free(out);
    mg_repo_status_init(out);

    MgIndex idx;
    if (!mg_index_init(&idx)) return MG_ERR_NOMEM;
    MgStatus st = mg_index_load(&idx, repo_root);
    if (st != MG_OK) {
        mg_index_free(&idx);
        return st;
    }

    /* Load HEAD commit's flattened tree (if any) */
    MgHashTable head_map;
    if (!mg_ht_init(&head_map, 64, free)) {
        mg_index_free(&idx);
        return MG_ERR_NOMEM;
    }

    char head_commit[MG_HASH_STR_SIZE] = {0};
    bool has_head = false;
    st = mg_refs_resolve_head(repo_root, head_commit, &has_head);
    if (st != MG_OK) {
        mg_ht_free(&head_map);
        mg_index_free(&idx);
        return st;
    }

    if (has_head) {
        MgCommit *hc = NULL;
        st = mg_commit_read(repo_root, head_commit, &hc);
        if (st != MG_OK) {
            mg_ht_free(&head_map);
            mg_index_free(&idx);
            return st;
        }
        st = mg_tree_flatten(repo_root, hc->tree_hash, &head_map);
        mg_commit_free(hc);
        if (st != MG_OK) {
            mg_ht_free(&head_map);
            mg_index_free(&idx);
            return st;
        }
    }

    /* Compare index vs HEAD */
    MgHTIter it;
    const char *path = NULL;
    void *val = NULL;
    mg_ht_iter_init(&it, &idx.map);
    while (mg_ht_iter_next(&it, &path, &val)) {
        const MgIndexEntry *ie = (const MgIndexEntry *)val;
        const char *head_hash = (const char *)mg_ht_get(&head_map, path);
        if (!head_hash) {
            mg_strlist_push(&out->staged_added, path);
        } else if (strcmp(head_hash, ie->hash) != 0) {
            mg_strlist_push(&out->staged_modified, path);
        }
    }

    mg_ht_iter_init(&it, &head_map);
    while (mg_ht_iter_next(&it, &path, &val)) {
        if (!mg_index_get(&idx, path)) {
            mg_strlist_push(&out->staged_deleted, path);
        }
    }

    /* Compare working directory vs index */
    MgStrList wt_files;
    mg_strlist_init(&wt_files);
    st = mg_walk_working_tree(repo_root, &wt_files);
    if (st != MG_OK) {
        mg_strlist_free(&wt_files);
        mg_ht_free(&head_map);
        mg_index_free(&idx);
        return st;
    }

    MgHashTable wt_set;
    if (!mg_ht_init(&wt_set, 64, NULL)) {
        mg_strlist_free(&wt_files);
        mg_ht_free(&head_map);
        mg_index_free(&idx);
        return MG_ERR_NOMEM;
    }

    for (size_t i = 0; i < wt_files.count; i++) {
        const char *rel = wt_files.items[i];
        mg_ht_set(&wt_set, rel, (void *)1, NULL);

        const MgIndexEntry *ie = mg_index_get(&idx, rel);
        if (!ie) {
            mg_strlist_push(&out->untracked, rel);
        } else {
            char full[MG_MAX_PATH];
            if (!mg_path_join(full, sizeof(full), repo_root, rel)) continue;
            uint64_t fsize = 0, mtime = 0;
            if (mg_file_stat(full, &fsize, &mtime, NULL) == MG_OK) {
                if (fsize != ie->size) {
                    mg_strlist_push(&out->modified, rel);
                } else {
                    char cur_hash[MG_HASH_STR_SIZE];
                    if (mg_sha256_hash_file_object(full, "blob", NULL, cur_hash) == MG_OK) {
                        if (strcmp(cur_hash, ie->hash) != 0) {
                            mg_strlist_push(&out->modified, rel);
                        }
                    }
                }
            }
        }
    }

    mg_ht_iter_init(&it, &idx.map);
    while (mg_ht_iter_next(&it, &path, &val)) {
        if (!mg_ht_contains(&wt_set, path)) {
            mg_strlist_push(&out->deleted, path);
        }
    }

    mg_strlist_sort(&out->staged_added);
    mg_strlist_sort(&out->staged_modified);
    mg_strlist_sort(&out->staged_deleted);
    mg_strlist_sort(&out->modified);
    mg_strlist_sort(&out->deleted);
    mg_strlist_sort(&out->untracked);

    mg_ht_free(&wt_set);
    mg_strlist_free(&wt_files);
    mg_ht_free(&head_map);
    mg_index_free(&idx);
    return MG_OK;
}

MgStatus mg_cmd_init(const char *target_dir, MgCmdResult *res) {
    const char *root = (target_dir && target_dir[0]) ? target_dir : ".";
    char minigit_dir[MG_MAX_PATH];
    if (!mg_path_join(minigit_dir, sizeof(minigit_dir), root, MINIGIT_DIR)) {
        res->status = MG_ERR_INVALID_ARG;
        snprintf(res->message, sizeof(res->message), "Invalid target path");
        return res->status;
    }

    if (mg_dir_exists(minigit_dir)) {
        res->status = MG_ERR_EXISTS;
        snprintf(res->message, sizeof(res->message), "Repository already initialized at %s", minigit_dir);
        return res->status;
    }

    const char *dirs[] = {
        MINIGIT_DIR,
        MINIGIT_OBJECTS_DIR,
        MINIGIT_REFS_DIR,
        MINIGIT_HEADS_DIR,
        MINIGIT_TMP_DIR
    };
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); i++) {
        char p[MG_MAX_PATH];
        if (!mg_path_join(p, sizeof(p), root, dirs[i])) {
            res->status = MG_ERR_INVALID_ARG;
            return res->status;
        }
        MgStatus st = mg_mkdir_p(p);
        if (st != MG_OK) {
            res->status = st;
            snprintf(res->message, sizeof(res->message), "Failed to create %s", p);
            return st;
        }
    }

    MgStatus st = mg_refs_set_head_sym(root, "main");
    if (st != MG_OK) {
        res->status = st;
        snprintf(res->message, sizeof(res->message), "Failed to write HEAD");
        return st;
    }

    MgIndex idx;
    if (!mg_index_init(&idx)) {
        res->status = MG_ERR_NOMEM;
        return MG_ERR_NOMEM;
    }
    st = mg_index_save(&idx, root);
    mg_index_free(&idx);
    if (st != MG_OK) {
        res->status = st;
        snprintf(res->message, sizeof(res->message), "Failed to initialize index");
        return st;
    }

    res->status = MG_OK;
    snprintf(res->message, sizeof(res->message), "Initialized empty MiniGit repository in %s", minigit_dir);
    return MG_OK;
}

static MgStatus stage_single_file(const char *repo_root, MgIndex *idx, const char *rel_path) {
    if (!mg_path_is_safe_rel(rel_path)) return MG_ERR_INVALID_ARG;
    char full[MG_MAX_PATH];
    if (!mg_path_join(full, sizeof(full), repo_root, rel_path)) return MG_ERR_INVALID_ARG;

    if (!mg_file_exists(full)) {
        if (mg_index_get(idx, rel_path)) {
            mg_index_remove(idx, rel_path);
            return MG_OK;
        }
        return MG_ERR_NOT_FOUND;
    }

    char hash[MG_HASH_STR_SIZE];
    uint64_t fsize = 0, mtime = 0;
    MgStatus st = mg_store_write_blob_file(repo_root, full, hash, &fsize);
    if (st != MG_OK) return st;

    st = mg_file_stat(full, &fsize, &mtime, NULL);
    if (st != MG_OK) return st;

    if (!mg_index_set(idx, rel_path, hash, fsize, mtime)) return MG_ERR_NOMEM;
    return MG_OK;
}

MgStatus mg_cmd_add(const char *repo_root, const char *const *paths, int path_count, MgCmdResult *res) {
    if (path_count <= 0) {
        res->status = MG_ERR_INVALID_ARG;
        snprintf(res->message, sizeof(res->message), "Nothing specified, nothing added");
        return res->status;
    }

    MgIndex idx;
    if (!mg_index_init(&idx)) {
        res->status = MG_ERR_NOMEM;
        return MG_ERR_NOMEM;
    }
    MgStatus st = mg_index_load(&idx, repo_root);
    if (st != MG_OK) {
        mg_index_free(&idx);
        res->status = st;
        snprintf(res->message, sizeof(res->message), "Failed to load index");
        return st;
    }

    int staged_count = 0;
    for (int i = 0; i < path_count; i++) {
        char norm[MG_MAX_PATH];
        if (strlen(paths[i]) >= sizeof(norm)) {
            mg_index_free(&idx);
            res->status = MG_ERR_INVALID_ARG;
            return MG_ERR_INVALID_ARG;
        }
        strcpy(norm, paths[i]);
        mg_path_normalize(norm);

        if (strcmp(norm, ".") == 0 || strcmp(norm, "") == 0) {
            MgStrList wt;
            mg_strlist_init(&wt);
            st = mg_walk_working_tree(repo_root, &wt);
            if (st != MG_OK) {
                mg_strlist_free(&wt);
                mg_index_free(&idx);
                res->status = st;
                return st;
            }
            for (size_t j = 0; j < wt.count; j++) {
                st = stage_single_file(repo_root, &idx, wt.items[j]);
                if (st != MG_OK) {
                    mg_strlist_free(&wt);
                    mg_index_free(&idx);
                    res->status = st;
                    return st;
                }
                staged_count++;
            }

            /* Remove tracked files that were deleted from disk */
            MgStrList to_remove;
            mg_strlist_init(&to_remove);
            MgHTIter it;
            const char *k = NULL;
            void *v = NULL;
            mg_ht_iter_init(&it, &idx.map);
            while (mg_ht_iter_next(&it, &k, &v)) {
                char full[MG_MAX_PATH];
                if (mg_path_join(full, sizeof(full), repo_root, k) && !mg_file_exists(full)) {
                    mg_strlist_push(&to_remove, k);
                }
            }
            for (size_t j = 0; j < to_remove.count; j++) {
                mg_index_remove(&idx, to_remove.items[j]);
                staged_count++;
            }
            mg_strlist_free(&to_remove);
            mg_strlist_free(&wt);
        } else {
            if (!mg_path_is_safe_rel(norm)) {
                mg_index_free(&idx);
                res->status = MG_ERR_INVALID_ARG;
                snprintf(res->message, sizeof(res->message), "Invalid path: %s", paths[i]);
                return MG_ERR_INVALID_ARG;
            }
            char full[MG_MAX_PATH];
            if (!mg_path_join(full, sizeof(full), repo_root, norm)) {
                mg_index_free(&idx);
                res->status = MG_ERR_INVALID_ARG;
                return MG_ERR_INVALID_ARG;
            }
            if (mg_dir_exists(full)) {
                MgStrList wt;
                mg_strlist_init(&wt);
                st = mg_walk_working_tree(repo_root, &wt);
                size_t nlen = strlen(norm);
                for (size_t j = 0; st == MG_OK && j < wt.count; j++) {
                    if (strncmp(wt.items[j], norm, nlen) == 0 && wt.items[j][nlen] == '/') {
                        st = stage_single_file(repo_root, &idx, wt.items[j]);
                        staged_count++;
                    }
                }
                mg_strlist_free(&wt);
                if (st != MG_OK) {
                    mg_index_free(&idx);
                    res->status = st;
                    return st;
                }
            } else {
                st = stage_single_file(repo_root, &idx, norm);
                if (st != MG_OK) {
                    mg_index_free(&idx);
                    res->status = st;
                    snprintf(res->message, sizeof(res->message), "Path not found: %s", paths[i]);
                    return st;
                }
                staged_count++;
            }
        }
    }

    st = mg_index_save(&idx, repo_root);
    mg_index_free(&idx);
    res->status = st;
    if (st == MG_OK) {
        snprintf(res->message, sizeof(res->message), "Staged %d path(s)", staged_count);
    } else {
        snprintf(res->message, sizeof(res->message), "Failed to save index");
    }
    return st;
}

MgStatus mg_cmd_rm(const char *repo_root, const char *const *paths, int path_count, MgCmdResult *res) {
    if (path_count <= 0) {
        res->status = MG_ERR_INVALID_ARG;
        snprintf(res->message, sizeof(res->message), "No paths specified");
        return res->status;
    }

    MgIndex idx;
    if (!mg_index_init(&idx)) {
        res->status = MG_ERR_NOMEM;
        return MG_ERR_NOMEM;
    }
    MgStatus st = mg_index_load(&idx, repo_root);
    if (st != MG_OK) {
        mg_index_free(&idx);
        res->status = st;
        return st;
    }

    int removed = 0;
    for (int i = 0; i < path_count; i++) {
        char norm[MG_MAX_PATH];
        if (strlen(paths[i]) >= sizeof(norm)) {
            mg_index_free(&idx);
            res->status = MG_ERR_INVALID_ARG;
            return MG_ERR_INVALID_ARG;
        }
        strcpy(norm, paths[i]);
        mg_path_normalize(norm);
        if (mg_index_remove(&idx, norm)) {
            removed++;
        } else {
            mg_index_free(&idx);
            res->status = MG_ERR_NOT_FOUND;
            snprintf(res->message, sizeof(res->message), "Path not in index: %s", paths[i]);
            return MG_ERR_NOT_FOUND;
        }
    }

    st = mg_index_save(&idx, repo_root);
    mg_index_free(&idx);
    res->status = st;
    if (st == MG_OK) {
        snprintf(res->message, sizeof(res->message), "Removed %d path(s) from index", removed);
    }
    return st;
}

MgStatus mg_cmd_status(const char *repo_root, MgRepoStatus *st_out, MgCmdResult *res) {
    MgStatus st = mg_compute_status(repo_root, st_out);
    res->status = st;
    if (st == MG_OK) {
        snprintf(res->message, sizeof(res->message), "Status computed");
    } else {
        snprintf(res->message, sizeof(res->message), "Failed to compute status");
    }
    return st;
}

MgStatus mg_cmd_commit(const char *repo_root, const char *message, const char *author,
                       bool allow_empty, MgCmdResult *res) {
    if (!message || !message[0]) {
        res->status = MG_ERR_INVALID_ARG;
        snprintf(res->message, sizeof(res->message), "Commit message cannot be empty");
        return MG_ERR_INVALID_ARG;
    }

    MgIndex idx;
    if (!mg_index_init(&idx)) {
        res->status = MG_ERR_NOMEM;
        return MG_ERR_NOMEM;
    }
    MgStatus st = mg_index_load(&idx, repo_root);
    if (st != MG_OK) {
        mg_index_free(&idx);
        res->status = st;
        return st;
    }

    char head_hash[MG_HASH_STR_SIZE] = {0};
    bool has_head = false;
    st = mg_refs_resolve_head(repo_root, head_hash, &has_head);
    if (st != MG_OK) {
        mg_index_free(&idx);
        res->status = st;
        return st;
    }

    if (!has_head && idx.map.count == 0 && !allow_empty) {
        mg_index_free(&idx);
        res->status = MG_ERR_INVALID_ARG;
        snprintf(res->message, sizeof(res->message), "Nothing staged for initial commit");
        return MG_ERR_INVALID_ARG;
    }

    char tree_hash[MG_HASH_STR_SIZE];
    st = mg_tree_build_from_index(repo_root, &idx, tree_hash);
    mg_index_free(&idx);
    if (st != MG_OK) {
        res->status = st;
        snprintf(res->message, sizeof(res->message), "Failed to build Merkle tree");
        return st;
    }

    if (has_head && !allow_empty) {
        MgCommit *parent = NULL;
        if (mg_commit_read(repo_root, head_hash, &parent) == MG_OK) {
            bool same = (strcmp(parent->tree_hash, tree_hash) == 0);
            mg_commit_free(parent);
            if (same) {
                res->status = MG_ERR_INVALID_ARG;
                snprintf(res->message, sizeof(res->message), "Nothing to commit, working tree clean");
                return MG_ERR_INVALID_ARG;
            }
        }
    }

    char parents[2][MG_HASH_STR_SIZE];
    memset(parents, 0, sizeof(parents));
    int pcount = 0;
    if (has_head) {
        memcpy(parents[0], head_hash, MG_HASH_STR_SIZE);
        pcount = 1;
    }

    char new_commit[MG_HASH_STR_SIZE];
    st = mg_commit_write(repo_root, tree_hash, parents, pcount, author, message,
                         (int64_t)time(NULL), new_commit);
    if (st != MG_OK) {
        res->status = st;
        snprintf(res->message, sizeof(res->message), "Failed to write commit object");
        return st;
    }

    st = mg_refs_advance_head(repo_root, new_commit);
    res->status = st;
    if (st == MG_OK) {
        memcpy(res->commit_hash, new_commit, MG_HASH_STR_SIZE);
        snprintf(res->message, sizeof(res->message), "Committed %.12s: %s", new_commit, message);
    }
    return st;
}

MgStatus mg_cmd_log(const char *repo_root, const char *target, bool json_mode, MgCmdResult *res) {
    char start_hash[MG_HASH_STR_SIZE] = {0};
    if (target && target[0]) {
        MgStatus st = mg_refs_resolve_target(repo_root, target, start_hash, NULL);
        if (st != MG_OK) {
            res->status = st;
            snprintf(res->message, sizeof(res->message), "Unknown revision: %s", target);
            return st;
        }
    } else {
        bool has_head = false;
        MgStatus st = mg_refs_resolve_head(repo_root, start_hash, &has_head);
        if (st != MG_OK) {
            res->status = st;
            return st;
        }
        if (!has_head) {
            res->status = MG_OK;
            snprintf(res->message, sizeof(res->message), "No commits yet");
            if (!json_mode) printf("No commits yet.\n");
            return MG_OK;
        }
    }

    MgCommitDAG dag;
    if (!mg_dag_init(&dag)) {
        res->status = MG_ERR_NOMEM;
        return MG_ERR_NOMEM;
    }
    MgStatus st = mg_dag_load_all(&dag, repo_root);
    if (st != MG_OK) {
        mg_dag_free(&dag);
        res->status = st;
        return st;
    }

    const MgCommit **commits = NULL;
    size_t count = 0;
    st = mg_dag_log(&dag, start_hash, &commits, &count);
    if (st == MG_OK && !json_mode) {
        for (size_t i = 0; i < count; i++) {
            const MgCommit *c = commits[i];
            printf("commit %s\n", c->hash);
            if (c->parent_count == 2) {
                printf("Merge: %.12s %.12s\n", c->parents[0], c->parents[1]);
            }
            printf("Author: %s\n", c->author);
            printf("Date:   %" PRId64 "\n", (int64_t)c->timestamp);
            printf("Tree:   %.12s\n", c->tree_hash);
            printf("\n    %s\n\n", c->message);
        }
    }

    free(commits);
    mg_dag_free(&dag);
    res->status = st;
    snprintf(res->message, sizeof(res->message), "Listed %" PRIu64 " commit(s)", (uint64_t)count);
    return st;
}

MgStatus mg_cmd_branch_list(const char *repo_root, bool json_mode, MgCmdResult *res) {
    MgBranchInfo *branches = NULL;
    size_t count = 0;
    MgStatus st = mg_refs_list_branches(repo_root, &branches, &count);
    if (st != MG_OK) {
        res->status = st;
        return st;
    }
    if (!json_mode) {
        for (size_t i = 0; i < count; i++) {
            printf("%c %-20s %.12s\n",
                   branches[i].is_current ? '*' : ' ',
                   branches[i].name,
                   branches[i].commit_hash);
        }
    }
    mg_refs_free_branches(branches, count);
    res->status = MG_OK;
    snprintf(res->message, sizeof(res->message), "Listed %" PRIu64 " branch(es)", (uint64_t)count);
    return MG_OK;
}

MgStatus mg_cmd_branch_create(const char *repo_root, const char *name, MgCmdResult *res) {
    if (!mg_branch_name_is_valid(name)) {
        res->status = MG_ERR_INVALID_ARG;
        snprintf(res->message, sizeof(res->message), "Invalid branch name: %s", name ? name : "");
        return MG_ERR_INVALID_ARG;
    }

    char existing[MG_HASH_STR_SIZE];
    if (mg_refs_read_branch(repo_root, name, existing) == MG_OK) {
        res->status = MG_ERR_EXISTS;
        snprintf(res->message, sizeof(res->message), "Branch '%s' already exists", name);
        return MG_ERR_EXISTS;
    }

    char head_hash[MG_HASH_STR_SIZE];
    bool has_head = false;
    MgStatus st = mg_refs_resolve_head(repo_root, head_hash, &has_head);
    if (st != MG_OK) {
        res->status = st;
        return st;
    }
    if (!has_head) {
        res->status = MG_ERR_NOT_FOUND;
        snprintf(res->message, sizeof(res->message), "Cannot create branch before initial commit");
        return MG_ERR_NOT_FOUND;
    }

    st = mg_refs_write_branch(repo_root, name, head_hash);
    res->status = st;
    if (st == MG_OK) {
        memcpy(res->commit_hash, head_hash, MG_HASH_STR_SIZE);
        snprintf(res->message, sizeof(res->message), "Created branch '%s' at %.12s", name, head_hash);
    }
    return st;
}

MgStatus mg_cmd_branch_delete(const char *repo_root, const char *name, MgCmdResult *res) {
    if (!mg_branch_name_is_valid(name)) {
        res->status = MG_ERR_INVALID_ARG;
        snprintf(res->message, sizeof(res->message), "Invalid branch name");
        return MG_ERR_INVALID_ARG;
    }

    bool detached = false;
    char head_ref[MG_MAX_PATH];
    if (mg_refs_read_head(repo_root, &detached, head_ref, sizeof(head_ref)) == MG_OK && !detached) {
        const char *prefix = "refs/heads/";
        if (strncmp(head_ref, prefix, strlen(prefix)) == 0 &&
            strcmp(head_ref + strlen(prefix), name) == 0) {
            res->status = MG_ERR_INVALID_ARG;
            snprintf(res->message, sizeof(res->message), "Cannot delete currently checked out branch '%s'", name);
            return MG_ERR_INVALID_ARG;
        }
    }

    MgStatus st = mg_refs_delete_branch(repo_root, name);
    res->status = st;
    if (st == MG_OK) {
        snprintf(res->message, sizeof(res->message), "Deleted branch '%s'", name);
    } else {
        snprintf(res->message, sizeof(res->message), "Branch '%s' not found", name);
    }
    return st;
}

MgStatus mg_cmd_checkout(const char *repo_root, const char *target, bool force, MgCmdResult *res) {
    char target_hash[MG_HASH_STR_SIZE];
    bool is_branch = false;
    MgStatus st = mg_refs_resolve_target(repo_root, target, target_hash, &is_branch);
    if (st != MG_OK) {
        res->status = st;
        snprintf(res->message, sizeof(res->message), "Target '%s' not found", target ? target : "");
        return st;
    }

    MgCommit *c = NULL;
    st = mg_commit_read(repo_root, target_hash, &c);
    if (st != MG_OK) {
        res->status = st;
        snprintf(res->message, sizeof(res->message), "Failed to read commit %.12s", target_hash);
        return st;
    }

    MgIndex idx;
    if (!mg_index_init(&idx)) {
        mg_commit_free(c);
        res->status = MG_ERR_NOMEM;
        return MG_ERR_NOMEM;
    }
    st = mg_index_load(&idx, repo_root);
    if (st != MG_OK) {
        mg_index_free(&idx);
        mg_commit_free(c);
        res->status = st;
        return st;
    }

    st = mg_tree_checkout(repo_root, c->tree_hash, &idx, force);
    mg_index_free(&idx);
    mg_commit_free(c);

    if (st != MG_OK) {
        res->status = st;
        if (st == MG_ERR_DIRTY) {
            snprintf(res->message, sizeof(res->message),
                     "Uncommitted changes would be overwritten (use --force to override)");
        } else {
            snprintf(res->message, sizeof(res->message), "Checkout failed: %s", mg_status_str(st));
        }
        return st;
    }

    if (is_branch) {
        st = mg_refs_set_head_sym(repo_root, target);
    } else {
        st = mg_refs_set_head_detached(repo_root, target_hash);
    }

    res->status = st;
    if (st == MG_OK) {
        memcpy(res->commit_hash, target_hash, MG_HASH_STR_SIZE);
        snprintf(res->message, sizeof(res->message),
                 is_branch ? "Switched to branch '%s' (%.12s)" : "HEAD detached at %.12s",
                 is_branch ? target : target_hash, target_hash);
    }
    return st;
}

static bool hash_eq_opt(const char *a, const char *b) {
    if (!a && !b) return true;
    if (!a || !b) return false;
    return strcmp(a, b) == 0;
}

static MgStatus write_conflict_file(const char *repo_root, const char *rel_path,
                                    const char *ours_hash, const char *theirs_hash,
                                    const char *theirs_label) {
    uint8_t *ours_data = NULL, *theirs_data = NULL;
    size_t ours_len = 0, theirs_len = 0;

    if (ours_hash) {
        MgObjType t;
        MgStatus st = mg_store_read_object(repo_root, ours_hash, &t, &ours_data, &ours_len);
        if (st != MG_OK) return st;
    }
    if (theirs_hash) {
        MgObjType t;
        MgStatus st = mg_store_read_object(repo_root, theirs_hash, &t, &theirs_data, &theirs_len);
        if (st != MG_OK) {
            free(ours_data);
            return st;
        }
    }

    MgBuf buf;
    mg_buf_init(&buf);
    mg_buf_append_str(&buf, "<<<<<<< HEAD\n");
    if (ours_data && ours_len > 0) {
        mg_buf_append(&buf, ours_data, ours_len);
        if (ours_data[ours_len - 1] != '\n') mg_buf_append_char(&buf, '\n');
    }
    mg_buf_append_str(&buf, "=======\n");
    if (theirs_data && theirs_len > 0) {
        mg_buf_append(&buf, theirs_data, theirs_len);
        if (theirs_data[theirs_len - 1] != '\n') mg_buf_append_char(&buf, '\n');
    }
    mg_buf_appendf(&buf, ">>>>>>> %s\n", theirs_label);

    free(ours_data);
    free(theirs_data);

    char full[MG_MAX_PATH];
    if (!mg_path_join(full, sizeof(full), repo_root, rel_path)) {
        mg_buf_free(&buf);
        return MG_ERR_INVALID_ARG;
    }
    MgStatus st = mg_write_file_atomic(full, buf.data, buf.len);
    mg_buf_free(&buf);
    return st;
}

MgStatus mg_cmd_merge(const char *repo_root, const char *target, const char *author, MgCmdResult *res) {
    char ours_hash[MG_HASH_STR_SIZE] = {0};
    bool has_head = false;
    MgStatus st = mg_refs_resolve_head(repo_root, ours_hash, &has_head);
    if (st != MG_OK) {
        res->status = st;
        return st;
    }
    if (!has_head) {
        res->status = MG_ERR_NOT_FOUND;
        snprintf(res->message, sizeof(res->message), "Cannot merge into unborn HEAD");
        return MG_ERR_NOT_FOUND;
    }

    char theirs_hash[MG_HASH_STR_SIZE] = {0};
    st = mg_refs_resolve_target(repo_root, target, theirs_hash, NULL);
    if (st != MG_OK) {
        res->status = st;
        snprintf(res->message, sizeof(res->message), "Merge target '%s' not found", target ? target : "");
        return st;
    }

    /* Check for dirty working tree before merging */
    MgRepoStatus wst;
    mg_repo_status_init(&wst);
    st = mg_compute_status(repo_root, &wst);
    if (st != MG_OK) {
        mg_repo_status_free(&wst);
        res->status = st;
        return st;
    }
    if (wst.modified.count > 0 || wst.deleted.count > 0 ||
        wst.staged_added.count > 0 || wst.staged_modified.count > 0 || wst.staged_deleted.count > 0) {
        mg_repo_status_free(&wst);
        res->status = MG_ERR_DIRTY;
        snprintf(res->message, sizeof(res->message), "Working tree or index has uncommitted changes");
        return MG_ERR_DIRTY;
    }
    mg_repo_status_free(&wst);

    MgCommitDAG dag;
    if (!mg_dag_init(&dag)) {
        res->status = MG_ERR_NOMEM;
        return MG_ERR_NOMEM;
    }
    st = mg_dag_load_all(&dag, repo_root);
    if (st != MG_OK) {
        mg_dag_free(&dag);
        res->status = st;
        return st;
    }

    char lca_hash[MG_HASH_STR_SIZE] = {0};
    st = mg_dag_find_lca(&dag, ours_hash, theirs_hash, lca_hash);
    if (st != MG_OK) {
        mg_dag_free(&dag);
        res->status = st;
        snprintf(res->message, sizeof(res->message), "No common ancestor (LCA) found");
        return st;
    }
    memcpy(res->lca_hash, lca_hash, MG_HASH_STR_SIZE);

    /* Case 1: Already up to date */
    if (strcmp(lca_hash, theirs_hash) == 0) {
        mg_dag_free(&dag);
        res->status = MG_OK;
        memcpy(res->commit_hash, ours_hash, MG_HASH_STR_SIZE);
        snprintf(res->message, sizeof(res->message), "Already up to date");
        return MG_OK;
    }

    /* Case 2: Fast-forward */
    if (strcmp(lca_hash, ours_hash) == 0) {
        const MgCommit *tc = mg_dag_get(&dag, theirs_hash);
        if (!tc) {
            mg_dag_free(&dag);
            res->status = MG_ERR_NOT_FOUND;
            return MG_ERR_NOT_FOUND;
        }
        MgIndex idx;
        if (!mg_index_init(&idx)) {
            mg_dag_free(&dag);
            res->status = MG_ERR_NOMEM;
            return MG_ERR_NOMEM;
        }
        st = mg_index_load(&idx, repo_root);
        if (st == MG_OK) st = mg_tree_checkout(repo_root, tc->tree_hash, &idx, false);
        mg_index_free(&idx);
        mg_dag_free(&dag);
        if (st != MG_OK) {
            res->status = st;
            return st;
        }
        st = mg_refs_advance_head(repo_root, theirs_hash);
        res->status = st;
        if (st == MG_OK) {
            memcpy(res->commit_hash, theirs_hash, MG_HASH_STR_SIZE);
            snprintf(res->message, sizeof(res->message), "Fast-forward merge to %.12s", theirs_hash);
        }
        return st;
    }

    /* Case 3: 3-Way Merge */
    const MgCommit *base_c = mg_dag_get(&dag, lca_hash);
    const MgCommit *ours_c = mg_dag_get(&dag, ours_hash);
    const MgCommit *theirs_c = mg_dag_get(&dag, theirs_hash);
    if (!base_c || !ours_c || !theirs_c) {
        mg_dag_free(&dag);
        res->status = MG_ERR_CORRUPT;
        return MG_ERR_CORRUPT;
    }

    MgHashTable base_map, ours_map, theirs_map, all_paths;
    if (!mg_ht_init(&base_map, 64, free) || !mg_ht_init(&ours_map, 64, free) ||
        !mg_ht_init(&theirs_map, 64, free) || !mg_ht_init(&all_paths, 64, NULL)) {
        mg_ht_free(&base_map);
        mg_ht_free(&ours_map);
        mg_ht_free(&theirs_map);
        mg_ht_free(&all_paths);
        mg_dag_free(&dag);
        res->status = MG_ERR_NOMEM;
        return MG_ERR_NOMEM;
    }

    st = mg_tree_flatten(repo_root, base_c->tree_hash, &base_map);
    if (st == MG_OK) st = mg_tree_flatten(repo_root, ours_c->tree_hash, &ours_map);
    if (st == MG_OK) st = mg_tree_flatten(repo_root, theirs_c->tree_hash, &theirs_map);
    if (st != MG_OK) {
        mg_ht_free(&base_map);
        mg_ht_free(&ours_map);
        mg_ht_free(&theirs_map);
        mg_ht_free(&all_paths);
        mg_dag_free(&dag);
        res->status = st;
        return st;
    }

    MgHTIter it;
    const char *k = NULL;
    void *v = NULL;
    mg_ht_iter_init(&it, &base_map);
    while (mg_ht_iter_next(&it, &k, &v)) mg_ht_set(&all_paths, k, (void *)1, NULL);
    mg_ht_iter_init(&it, &ours_map);
    while (mg_ht_iter_next(&it, &k, &v)) mg_ht_set(&all_paths, k, (void *)1, NULL);
    mg_ht_iter_init(&it, &theirs_map);
    while (mg_ht_iter_next(&it, &k, &v)) mg_ht_set(&all_paths, k, (void *)1, NULL);

    MgIndex new_idx;
    if (!mg_index_init(&new_idx)) {
        mg_ht_free(&base_map);
        mg_ht_free(&ours_map);
        mg_ht_free(&theirs_map);
        mg_ht_free(&all_paths);
        mg_dag_free(&dag);
        res->status = MG_ERR_NOMEM;
        return MG_ERR_NOMEM;
    }

    MgStrList paths_sorted;
    mg_strlist_init(&paths_sorted);
    mg_ht_iter_init(&it, &all_paths);
    while (mg_ht_iter_next(&it, &k, &v)) mg_strlist_push(&paths_sorted, k);
    mg_strlist_sort(&paths_sorted);

    for (size_t i = 0; i < paths_sorted.count; i++) {
        const char *path = paths_sorted.items[i];
        const char *bh = (const char *)mg_ht_get(&base_map, path);
        const char *oh = (const char *)mg_ht_get(&ours_map, path);
        const char *th = (const char *)mg_ht_get(&theirs_map, path);

        const char *chosen = NULL;
        bool conflict = false;

        if (hash_eq_opt(oh, th)) {
            chosen = oh;
        } else if (hash_eq_opt(oh, bh)) {
            chosen = th;
        } else if (hash_eq_opt(th, bh)) {
            chosen = oh;
        } else {
            conflict = true;
        }

        char full[MG_MAX_PATH];
        if (!mg_path_join(full, sizeof(full), repo_root, path)) continue;

        if (conflict) {
            mg_strlist_push(&res->conflicts, path);
            write_conflict_file(repo_root, path, oh, th, target);
        } else if (!chosen) {
            if (mg_file_exists(full)) mg_remove_file(full);
        } else {
            if (!hash_eq_opt(oh, chosen) || !mg_file_exists(full)) {
                mg_store_write_blob_to_file(repo_root, chosen, full);
            }
            uint64_t fsz = 0, mt = 0;
            if (mg_file_stat(full, &fsz, &mt, NULL) == MG_OK) {
                mg_index_set(&new_idx, path, chosen, fsz, mt);
            }
        }
    }

    mg_strlist_free(&paths_sorted);
    mg_ht_free(&base_map);
    mg_ht_free(&ours_map);
    mg_ht_free(&theirs_map);
    mg_ht_free(&all_paths);
    mg_dag_free(&dag);

    if (res->conflicts.count > 0) {
        mg_index_save(&new_idx, repo_root);
        mg_index_free(&new_idx);
        res->status = MG_ERR_CONFLICT;
        snprintf(res->message, sizeof(res->message),
                 "Merge conflict in %" PRIu64 " file(s); resolve conflicts and commit",
                 (uint64_t)res->conflicts.count);
        return MG_ERR_CONFLICT;
    }

    char merged_tree[MG_HASH_STR_SIZE];
    st = mg_tree_build_from_index(repo_root, &new_idx, merged_tree);
    if (st == MG_OK) st = mg_index_save(&new_idx, repo_root);
    mg_index_free(&new_idx);
    if (st != MG_OK) {
        res->status = st;
        return st;
    }

    char parents[2][MG_HASH_STR_SIZE];
    memcpy(parents[0], ours_hash, MG_HASH_STR_SIZE);
    memcpy(parents[1], theirs_hash, MG_HASH_STR_SIZE);

    char msg[256];
    snprintf(msg, sizeof(msg), "Merge '%s' into HEAD", target);

    char merge_commit[MG_HASH_STR_SIZE];
    st = mg_commit_write(repo_root, merged_tree, parents, 2, author, msg,
                         (int64_t)time(NULL), merge_commit);
    if (st != MG_OK) {
        res->status = st;
        return st;
    }

    st = mg_refs_advance_head(repo_root, merge_commit);
    res->status = st;
    if (st == MG_OK) {
        memcpy(res->commit_hash, merge_commit, MG_HASH_STR_SIZE);
        snprintf(res->message, sizeof(res->message),
                 "Merged '%s' (LCA %.12s) -> %.12s", target, lca_hash, merge_commit);
    }
    return st;
}
