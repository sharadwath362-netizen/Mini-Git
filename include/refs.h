#ifndef MINIGIT_REFS_H
#define MINIGIT_REFS_H

#include "common.h"

typedef struct {
    char *name;
    char commit_hash[MG_HASH_STR_SIZE];
    bool is_current;
} MgBranchInfo;

bool mg_branch_name_is_valid(const char *name);

MgStatus mg_refs_read_head(const char *repo_root, bool *is_detached_out,
                           char *ref_or_hash_out, size_t out_size);

/* Resolves HEAD to a commit hash. Sets *has_commit_out = false if unborn branch. */
MgStatus mg_refs_resolve_head(const char *repo_root,
                              char commit_hash_out[MG_HASH_STR_SIZE],
                              bool *has_commit_out);

MgStatus mg_refs_set_head_sym(const char *repo_root, const char *branch_name);
MgStatus mg_refs_set_head_detached(const char *repo_root, const char *commit_hash);

MgStatus mg_refs_read_branch(const char *repo_root, const char *branch_name,
                             char hash_out[MG_HASH_STR_SIZE]);
MgStatus mg_refs_write_branch(const char *repo_root, const char *branch_name,
                              const char *commit_hash);
MgStatus mg_refs_delete_branch(const char *repo_root, const char *branch_name);

/* Advances active branch if HEAD is symbolic, or updates detached HEAD. */
MgStatus mg_refs_advance_head(const char *repo_root, const char *new_commit_hash);

MgStatus mg_refs_list_branches(const char *repo_root, MgBranchInfo **branches_out, size_t *count_out);
void mg_refs_free_branches(MgBranchInfo *branches, size_t count);

/* Resolves "HEAD", branch name, full 64-hex commit hash, or unique >=4-char hex prefix.
 * If is_branch_out != NULL, sets true if target matched a branch name. */
MgStatus mg_refs_resolve_target(const char *repo_root, const char *target,
                                char commit_hash_out[MG_HASH_STR_SIZE],
                                bool *is_branch_out);

#endif /* MINIGIT_REFS_H */
