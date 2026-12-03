#ifndef MINIGIT_COMMANDS_H
#define MINIGIT_COMMANDS_H

#include "common.h"

typedef struct {
    MgStatus status;
    char command[32];
    char message[512];
    char commit_hash[MG_HASH_STR_SIZE];
    char lca_hash[MG_HASH_STR_SIZE];
    MgStrList conflicts;
} MgCmdResult;

void mg_cmd_result_init(MgCmdResult *res, const char *cmd);
void mg_cmd_result_free(MgCmdResult *res);

typedef struct {
    MgStrList staged_added;
    MgStrList staged_modified;
    MgStrList staged_deleted;
    MgStrList modified;
    MgStrList deleted;
    MgStrList untracked;
} MgRepoStatus;

void mg_repo_status_init(MgRepoStatus *st);
void mg_repo_status_free(MgRepoStatus *st);
MgStatus mg_compute_status(const char *repo_root, MgRepoStatus *out);

MgStatus mg_cmd_init(const char *target_dir, MgCmdResult *res);
MgStatus mg_cmd_add(const char *repo_root, const char *const *paths, int path_count, MgCmdResult *res);
MgStatus mg_cmd_rm(const char *repo_root, const char *const *paths, int path_count, MgCmdResult *res);
MgStatus mg_cmd_status(const char *repo_root, MgRepoStatus *st_out, MgCmdResult *res);
MgStatus mg_cmd_commit(const char *repo_root, const char *message, const char *author,
                       bool allow_empty, MgCmdResult *res);
MgStatus mg_cmd_log(const char *repo_root, const char *target, bool json_mode, MgCmdResult *res);
MgStatus mg_cmd_branch_list(const char *repo_root, bool json_mode, MgCmdResult *res);
MgStatus mg_cmd_branch_create(const char *repo_root, const char *name, MgCmdResult *res);
MgStatus mg_cmd_branch_delete(const char *repo_root, const char *name, MgCmdResult *res);
MgStatus mg_cmd_checkout(const char *repo_root, const char *target, bool force, MgCmdResult *res);
MgStatus mg_cmd_merge(const char *repo_root, const char *target, const char *author, MgCmdResult *res);

#endif /* MINIGIT_COMMANDS_H */
