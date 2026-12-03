#include "commands.h"
#include "common.h"
#include "json_export.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void print_usage(void) {
    printf(
        "MiniGit - Content-Addressable Version Control Engine\n\n"
        "Usage: minigit [--repo <dir>] [--json] <command> [args...]\n\n"
        "Commands:\n"
        "  init [dir]                     Initialize a new .minigit repository\n"
        "  add <path...>                  Stage file(s) or directory (use '.' for all)\n"
        "  rm <path...>                   Remove file(s) from the staging index\n"
        "  status                         Show staged, modified, deleted, and untracked files\n"
        "  commit -m <msg> [--author <a>] [--allow-empty]\n"
        "                                 Record a new commit in the DAG\n"
        "  log [branch|hash]              Show commit history\n"
        "  branch [name | -d <name>]      List, create, or delete branches\n"
        "  checkout <branch|hash> [--force]\n"
        "                                 Switch branches or restore working tree\n"
        "  merge <branch|hash> [--author <a>]\n"
        "                                 3-way merge using DAG Lowest Common Ancestor\n"
        "  state | export-json            Export full repository state as JSON\n"
    );
}

static void print_str_section(const char *title, const MgStrList *list) {
    if (list->count == 0) return;
    printf("%s:\n", title);
    for (size_t i = 0; i < list->count; i++) {
        printf("  %s\n", list->items[i]);
    }
}

int main(int argc, char **argv) {
    bool json_mode = false;
    const char *repo_override = NULL;

    /* Extract global flags (--json, --repo <dir>) from anywhere in argv */
    const char **args = (const char **)calloc((size_t)argc, sizeof(char *));
    if (!args) return 1;
    int nargs = 0;

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) {
            json_mode = true;
        } else if (strcmp(argv[i], "--repo") == 0 && i + 1 < argc) {
            repo_override = argv[++i];
        } else {
            args[nargs++] = argv[i];
        }
    }

    if (nargs == 0 || strcmp(args[0], "--help") == 0 || strcmp(args[0], "-h") == 0) {
        print_usage();
        free(args);
        return 0;
    }

    const char *cmd = args[0];
    MgCmdResult res;
    mg_cmd_result_init(&res, cmd);

    char repo_root[MG_MAX_PATH] = {0};

    if (strcmp(cmd, "init") == 0) {
        const char *target = (nargs >= 2) ? args[1] : (repo_override ? repo_override : ".");
        MgStatus st = mg_cmd_init(target, &res);
        if (st == MG_OK) {
            mg_find_repo_root(target, repo_root, sizeof(repo_root));
        } else {
            snprintf(repo_root, sizeof(repo_root), "%s", target);
        }
        if (json_mode) {
            MgBuf jb;
            mg_buf_init(&jb);
            mg_export_repo_json(repo_root, &res, &jb);
            fwrite(jb.data, 1, jb.len, stdout);
            mg_buf_free(&jb);
        } else {
            printf("%s\n", res.message);
        }
        int code = (res.status == MG_OK) ? 0 : 1;
        mg_cmd_result_free(&res);
        free(args);
        return code;
    }

    /* All other commands require an existing repository */
    MgStatus root_st = mg_find_repo_root(repo_override, repo_root, sizeof(repo_root));
    if (root_st != MG_OK) {
        res.status = MG_ERR_NOT_REPO;
        snprintf(res.message, sizeof(res.message), "Not a minigit repository (or any parent)");
        if (json_mode) {
            MgBuf jb;
            mg_buf_init(&jb);
            mg_export_repo_json("", &res, &jb);
            fwrite(jb.data, 1, jb.len, stdout);
            mg_buf_free(&jb);
        } else {
            fprintf(stderr, "error: %s\n", res.message);
        }
        mg_cmd_result_free(&res);
        free(args);
        return 1;
    }

    if (strcmp(cmd, "add") == 0) {
        mg_cmd_add(repo_root, args + 1, nargs - 1, &res);
    } else if (strcmp(cmd, "rm") == 0) {
        mg_cmd_rm(repo_root, args + 1, nargs - 1, &res);
    } else if (strcmp(cmd, "status") == 0) {
        MgRepoStatus wst;
        mg_repo_status_init(&wst);
        mg_cmd_status(repo_root, &wst, &res);
        if (!json_mode && res.status == MG_OK) {
            print_str_section("Changes to be committed (added)", &wst.staged_added);
            print_str_section("Changes to be committed (modified)", &wst.staged_modified);
            print_str_section("Changes to be committed (deleted)", &wst.staged_deleted);
            print_str_section("Modified (not staged)", &wst.modified);
            print_str_section("Deleted (not staged)", &wst.deleted);
            print_str_section("Untracked files", &wst.untracked);
            if (wst.staged_added.count == 0 && wst.staged_modified.count == 0 &&
                wst.staged_deleted.count == 0 && wst.modified.count == 0 &&
                wst.deleted.count == 0 && wst.untracked.count == 0) {
                printf("Working tree clean.\n");
            }
        }
        mg_repo_status_free(&wst);
    } else if (strcmp(cmd, "commit") == 0) {
        const char *msg = NULL;
        const char *author = NULL;
        bool allow_empty = false;
        for (int i = 1; i < nargs; i++) {
            if (strcmp(args[i], "-m") == 0 && i + 1 < nargs) {
                msg = args[++i];
            } else if (strcmp(args[i], "--author") == 0 && i + 1 < nargs) {
                author = args[++i];
            } else if (strcmp(args[i], "--allow-empty") == 0) {
                allow_empty = true;
            }
        }
        mg_cmd_commit(repo_root, msg, author, allow_empty, &res);
    } else if (strcmp(cmd, "log") == 0) {
        const char *target = (nargs >= 2) ? args[1] : NULL;
        mg_cmd_log(repo_root, target, json_mode, &res);
    } else if (strcmp(cmd, "branch") == 0) {
        if (nargs == 1) {
            mg_cmd_branch_list(repo_root, json_mode, &res);
        } else if (nargs == 3 && strcmp(args[1], "-d") == 0) {
            mg_cmd_branch_delete(repo_root, args[2], &res);
        } else if (nargs == 2) {
            mg_cmd_branch_create(repo_root, args[1], &res);
        } else {
            res.status = MG_ERR_INVALID_ARG;
            snprintf(res.message, sizeof(res.message), "Usage: minigit branch [name | -d <name>]");
        }
    } else if (strcmp(cmd, "checkout") == 0) {
        const char *target = NULL;
        bool force = false;
        for (int i = 1; i < nargs; i++) {
            if (strcmp(args[i], "--force") == 0 || strcmp(args[i], "-f") == 0) {
                force = true;
            } else if (!target) {
                target = args[i];
            }
        }
        mg_cmd_checkout(repo_root, target, force, &res);
    } else if (strcmp(cmd, "merge") == 0) {
        const char *target = NULL;
        const char *author = NULL;
        for (int i = 1; i < nargs; i++) {
            if (strcmp(args[i], "--author") == 0 && i + 1 < nargs) {
                author = args[++i];
            } else if (!target) {
                target = args[i];
            }
        }
        mg_cmd_merge(repo_root, target, author, &res);
    } else if (strcmp(cmd, "state") == 0 || strcmp(cmd, "export-json") == 0) {
        json_mode = true;
        res.status = MG_OK;
        snprintf(res.message, sizeof(res.message), "Repository state exported");
    } else {
        res.status = MG_ERR_INVALID_ARG;
        snprintf(res.message, sizeof(res.message), "Unknown command: %s", cmd);
    }

    if (json_mode) {
        MgBuf jb;
        mg_buf_init(&jb);
        mg_export_repo_json(repo_root, &res, &jb);
        fwrite(jb.data, 1, jb.len, stdout);
        mg_buf_free(&jb);
    } else if (strcmp(cmd, "status") != 0 && strcmp(cmd, "log") != 0 &&
               !(strcmp(cmd, "branch") == 0 && nargs == 1)) {
        if (res.status == MG_OK) {
            printf("%s\n", res.message);
        } else {
            fprintf(stderr, "error: %s\n", res.message);
            for (size_t i = 0; i < res.conflicts.count; i++) {
                fprintf(stderr, "  CONFLICT: %s\n", res.conflicts.items[i]);
            }
        }
    }

    int exit_code = (res.status == MG_OK) ? 0 : 1;
    mg_cmd_result_free(&res);
    free(args);
    return exit_code;
}
