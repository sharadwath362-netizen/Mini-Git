#ifndef MINIGIT_JSON_EXPORT_H
#define MINIGIT_JSON_EXPORT_H

#include "commands.h"
#include "common.h"

/* Build complete repository state + optional command_result as JSON into out_buf. */
MgStatus mg_export_repo_json(const char *repo_root, const MgCmdResult *cmd_res, MgBuf *out_buf);

#endif /* MINIGIT_JSON_EXPORT_H */
