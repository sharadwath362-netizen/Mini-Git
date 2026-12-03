#include "json_export.h"
#include "dag.h"
#include "index.h"
#include "refs.h"
#include "store.h"
#include "tree.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void json_append_escaped(MgBuf *b, const char *s) {
    mg_buf_append_char(b, '"');
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
            unsigned char c = *p;
            switch (c) {
                case '"':  mg_buf_append_str(b, "\\\""); break;
                case '\\': mg_buf_append_str(b, "\\\\"); break;
                case '\b': mg_buf_append_str(b, "\\b"); break;
                case '\f': mg_buf_append_str(b, "\\f"); break;
                case '\n': mg_buf_append_str(b, "\\n"); break;
                case '\r': mg_buf_append_str(b, "\\r"); break;
                case '\t': mg_buf_append_str(b, "\\t"); break;
                default:
                    if (c < 0x20) {
                        mg_buf_appendf(b, "\\u%04x", (unsigned int)c);
                    } else {
                        mg_buf_append_char(b, (char)c);
                    }
                    break;
            }
        }
    }
    mg_buf_append_char(b, '"');
}

static void json_append_strlist(MgBuf *b, const MgStrList *list) {
    mg_buf_append_char(b, '[');
    for (size_t i = 0; i < list->count; i++) {
        if (i > 0) mg_buf_append_char(b, ',');
        json_append_escaped(b, list->items[i]);
    }
    mg_buf_append_char(b, ']');
}

static int cmp_commit_ptr_desc(const void *a, const void *b) {
    const MgCommit *ca = *(const MgCommit *const *)a;
    const MgCommit *cb = *(const MgCommit *const *)b;
    if (cb->timestamp > ca->timestamp) return 1;
    if (cb->timestamp < ca->timestamp) return -1;
    return strcmp(ca->hash, cb->hash);
}

MgStatus mg_export_repo_json(const char *repo_root, const MgCmdResult *cmd_res, MgBuf *out_buf) {
    mg_buf_append_str(out_buf, "{\n");

    /* 1. command_result */
    if (cmd_res) {
        mg_buf_append_str(out_buf, "  \"command_result\": {\n");
        mg_buf_appendf(out_buf, "    \"ok\": %s,\n", (cmd_res->status == MG_OK) ? "true" : "false");
        mg_buf_appendf(out_buf, "    \"status_code\": %d,\n", (int)cmd_res->status);
        mg_buf_append_str(out_buf, "    \"command\": ");
        json_append_escaped(out_buf, cmd_res->command);
        mg_buf_append_str(out_buf, ",\n    \"message\": ");
        json_append_escaped(out_buf, cmd_res->message);
        mg_buf_append_str(out_buf, ",\n    \"commit_hash\": ");
        if (cmd_res->commit_hash[0]) json_append_escaped(out_buf, cmd_res->commit_hash);
        else mg_buf_append_str(out_buf, "null");
        mg_buf_append_str(out_buf, ",\n    \"lca_hash\": ");
        if (cmd_res->lca_hash[0]) json_append_escaped(out_buf, cmd_res->lca_hash);
        else mg_buf_append_str(out_buf, "null");
        mg_buf_append_str(out_buf, ",\n    \"conflicts\": ");
        json_append_strlist(out_buf, &cmd_res->conflicts);
        mg_buf_append_str(out_buf, "\n  },\n");
    }

    mg_buf_append_str(out_buf, "  \"repo_root\": ");
    json_append_escaped(out_buf, repo_root ? repo_root : "");
    mg_buf_append_str(out_buf, ",\n");

    char minigit_dir[MG_MAX_PATH];
    bool initialized = (repo_root && repo_root[0] &&
                        mg_path_join(minigit_dir, sizeof(minigit_dir), repo_root, MINIGIT_DIR) &&
                        mg_dir_exists(minigit_dir));
    mg_buf_appendf(out_buf, "  \"repo_initialized\": %s", initialized ? "true" : "false");

    if (!initialized) {
        mg_buf_append_str(out_buf, "\n}\n");
        return MG_OK;
    }

    /* 2. HEAD */
    bool detached = false;
    char head_ref[MG_MAX_PATH] = {0};
    char head_commit[MG_HASH_STR_SIZE] = {0};
    bool has_head_commit = false;
    mg_refs_read_head(repo_root, &detached, head_ref, sizeof(head_ref));
    mg_refs_resolve_head(repo_root, head_commit, &has_head_commit);

    mg_buf_append_str(out_buf, ",\n  \"head\": {\n");
    mg_buf_appendf(out_buf, "    \"detached\": %s,\n", detached ? "true" : "false");
    mg_buf_append_str(out_buf, "    \"ref\": ");
    if (!detached && head_ref[0]) json_append_escaped(out_buf, head_ref);
    else mg_buf_append_str(out_buf, "null");
    mg_buf_append_str(out_buf, ",\n    \"commit\": ");
    if (has_head_commit) json_append_escaped(out_buf, head_commit);
    else mg_buf_append_str(out_buf, "null");
    mg_buf_append_str(out_buf, "\n  },\n");

    /* 3. Branches */
    MgBranchInfo *branches = NULL;
    size_t branch_count = 0;
    mg_refs_list_branches(repo_root, &branches, &branch_count);
    mg_buf_append_str(out_buf, "  \"branches\": [");
    for (size_t i = 0; i < branch_count; i++) {
        if (i > 0) mg_buf_append_char(out_buf, ',');
        mg_buf_append_str(out_buf, "\n    { \"name\": ");
        json_append_escaped(out_buf, branches[i].name);
        mg_buf_append_str(out_buf, ", \"commit\": ");
        json_append_escaped(out_buf, branches[i].commit_hash);
        mg_buf_appendf(out_buf, ", \"is_current\": %s }", branches[i].is_current ? "true" : "false");
    }
    mg_buf_append_str(out_buf, branch_count ? "\n  ],\n" : "],\n");
    mg_refs_free_branches(branches, branch_count);

    /* 4. Objects: commits, trees, blobs */
    MgStrList obj_hashes;
    mg_strlist_init(&obj_hashes);
    mg_store_list_objects(repo_root, &obj_hashes);

    MgCommitDAG dag;
    mg_dag_init(&dag);
    mg_dag_load_all(&dag, repo_root);

    size_t commit_count = dag.nodes.count;
    const MgCommit **commit_arr = commit_count ? (const MgCommit **)malloc(commit_count * sizeof(MgCommit *)) : NULL;
    size_t ci = 0;
    MgHTIter it;
    const char *k = NULL;
    void *v = NULL;
    mg_ht_iter_init(&it, &dag.nodes);
    while (mg_ht_iter_next(&it, &k, &v) && ci < commit_count) {
        commit_arr[ci++] = (const MgCommit *)v;
    }
    if (ci > 1) qsort(commit_arr, ci, sizeof(MgCommit *), cmp_commit_ptr_desc);

    mg_buf_append_str(out_buf, "  \"commits\": [");
    for (size_t i = 0; i < ci; i++) {
        const MgCommit *c = commit_arr[i];
        char short_h[13];
        snprintf(short_h, sizeof(short_h), "%.12s", c->hash);
        if (i > 0) mg_buf_append_char(out_buf, ',');
        mg_buf_append_str(out_buf, "\n    {\n      \"hash\": ");
        json_append_escaped(out_buf, c->hash);
        mg_buf_append_str(out_buf, ",\n      \"short_hash\": ");
        json_append_escaped(out_buf, short_h);
        mg_buf_append_str(out_buf, ",\n      \"tree\": ");
        json_append_escaped(out_buf, c->tree_hash);
        mg_buf_append_str(out_buf, ",\n      \"parents\": [");
        for (int p = 0; p < c->parent_count; p++) {
            if (p > 0) mg_buf_append_str(out_buf, ", ");
            json_append_escaped(out_buf, c->parents[p]);
        }
        mg_buf_appendf(out_buf, "],\n      \"timestamp\": %" PRId64 ",\n      \"author\": ", (int64_t)c->timestamp);
        json_append_escaped(out_buf, c->author);
        mg_buf_append_str(out_buf, ",\n      \"message\": ");
        json_append_escaped(out_buf, c->message);
        mg_buf_append_str(out_buf, "\n    }");
    }
    mg_buf_append_str(out_buf, ci ? "\n  ],\n" : "],\n");
    free(commit_arr);
    mg_dag_free(&dag);

    /* Trees */
    mg_buf_append_str(out_buf, "  \"trees\": [");
    size_t tree_count = 0;
    for (size_t i = 0; i < obj_hashes.count; i++) {
        MgObjType t;
        if (mg_store_stat_object(repo_root, obj_hashes.items[i], &t, NULL) == MG_OK && t == MG_OBJ_TREE) {
            MgTreeEntry *entries = NULL;
            size_t ecount = 0;
            if (mg_tree_read(repo_root, obj_hashes.items[i], &entries, &ecount) == MG_OK) {
                char short_t[13];
                snprintf(short_t, sizeof(short_t), "%.12s", obj_hashes.items[i]);
                if (tree_count > 0) mg_buf_append_char(out_buf, ',');
                mg_buf_append_str(out_buf, "\n    {\n      \"hash\": ");
                json_append_escaped(out_buf, obj_hashes.items[i]);
                mg_buf_append_str(out_buf, ",\n      \"short_hash\": ");
                json_append_escaped(out_buf, short_t);
                mg_buf_append_str(out_buf, ",\n      \"entries\": [");
                for (size_t j = 0; j < ecount; j++) {
                    char short_e[13];
                    snprintf(short_e, sizeof(short_e), "%.12s", entries[j].hash);
                    if (j > 0) mg_buf_append_char(out_buf, ',');
                    mg_buf_append_str(out_buf, "\n        { \"mode\": ");
                    json_append_escaped(out_buf, entries[j].mode);
                    mg_buf_append_str(out_buf, ", \"type\": ");
                    json_append_escaped(out_buf, mg_obj_type_str(entries[j].type));
                    mg_buf_append_str(out_buf, ", \"hash\": ");
                    json_append_escaped(out_buf, entries[j].hash);
                    mg_buf_append_str(out_buf, ", \"short_hash\": ");
                    json_append_escaped(out_buf, short_e);
                    mg_buf_append_str(out_buf, ", \"name\": ");
                    json_append_escaped(out_buf, entries[j].name);
                    mg_buf_append_str(out_buf, " }");
                }
                mg_buf_append_str(out_buf, ecount ? "\n      ]\n    }" : "]\n    }");
                mg_tree_entries_free(entries, ecount);
                tree_count++;
            }
        }
    }
    mg_buf_append_str(out_buf, tree_count ? "\n  ],\n" : "],\n");

    /* Blobs */
    mg_buf_append_str(out_buf, "  \"blobs\": [");
    size_t blob_count = 0;
    for (size_t i = 0; i < obj_hashes.count; i++) {
        MgObjType t;
        uint64_t sz = 0;
        if (mg_store_stat_object(repo_root, obj_hashes.items[i], &t, &sz) == MG_OK && t == MG_OBJ_BLOB) {
            char short_b[13];
            snprintf(short_b, sizeof(short_b), "%.12s", obj_hashes.items[i]);
            if (blob_count > 0) mg_buf_append_char(out_buf, ',');
            mg_buf_append_str(out_buf, "\n    { \"hash\": ");
            json_append_escaped(out_buf, obj_hashes.items[i]);
            mg_buf_append_str(out_buf, ", \"short_hash\": ");
            json_append_escaped(out_buf, short_b);
            mg_buf_appendf(out_buf, ", \"size\": %" PRIu64 " }", (uint64_t)sz);
            blob_count++;
        }
    }
    mg_buf_append_str(out_buf, blob_count ? "\n  ],\n" : "],\n");
    mg_strlist_free(&obj_hashes);

    /* 5. Index */
    MgIndex idx;
    mg_index_init(&idx);
    mg_index_load(&idx, repo_root);
    size_t idx_count = 0;
    MgIndexEntry **idx_entries = mg_index_sorted_entries(&idx, &idx_count);
    mg_buf_append_str(out_buf, "  \"index\": [");
    for (size_t i = 0; i < idx_count; i++) {
        char short_i[13];
        snprintf(short_i, sizeof(short_i), "%.12s", idx_entries[i]->hash);
        if (i > 0) mg_buf_append_char(out_buf, ',');
        mg_buf_append_str(out_buf, "\n    { \"path\": ");
        json_append_escaped(out_buf, idx_entries[i]->path);
        mg_buf_append_str(out_buf, ", \"hash\": ");
        json_append_escaped(out_buf, idx_entries[i]->hash);
        mg_buf_append_str(out_buf, ", \"short_hash\": ");
        json_append_escaped(out_buf, short_i);
        mg_buf_appendf(out_buf, ", \"size\": %" PRIu64 ", \"mtime\": %" PRIu64 " }",
                       (uint64_t)idx_entries[i]->size,
                       (uint64_t)idx_entries[i]->mtime);
    }
    mg_buf_append_str(out_buf, idx_count ? "\n  ],\n" : "],\n");
    free(idx_entries);
    mg_index_free(&idx);

    /* 6. Status */
    MgRepoStatus wst;
    mg_repo_status_init(&wst);
    mg_compute_status(repo_root, &wst);
    mg_buf_append_str(out_buf, "  \"status\": {\n");
    mg_buf_append_str(out_buf, "    \"staged_added\": ");    json_append_strlist(out_buf, &wst.staged_added);
    mg_buf_append_str(out_buf, ",\n    \"staged_modified\": "); json_append_strlist(out_buf, &wst.staged_modified);
    mg_buf_append_str(out_buf, ",\n    \"staged_deleted\": ");  json_append_strlist(out_buf, &wst.staged_deleted);
    mg_buf_append_str(out_buf, ",\n    \"modified\": ");        json_append_strlist(out_buf, &wst.modified);
    mg_buf_append_str(out_buf, ",\n    \"deleted\": ");         json_append_strlist(out_buf, &wst.deleted);
    mg_buf_append_str(out_buf, ",\n    \"untracked\": ");       json_append_strlist(out_buf, &wst.untracked);
    mg_buf_append_str(out_buf, "\n  }\n}\n");
    mg_repo_status_free(&wst);

    return MG_OK;
}
