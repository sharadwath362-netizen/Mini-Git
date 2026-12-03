#ifndef MINIGIT_COMMON_H
#define MINIGIT_COMMON_H

#include <inttypes.h>
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#define MINIGIT_DIR         ".minigit"
#define MINIGIT_OBJECTS_DIR ".minigit/objects"
#define MINIGIT_REFS_DIR    ".minigit/refs"
#define MINIGIT_HEADS_DIR   ".minigit/refs/heads"
#define MINIGIT_HEAD_FILE   ".minigit/HEAD"
#define MINIGIT_INDEX_FILE  ".minigit/index"
#define MINIGIT_TMP_DIR     ".minigit/tmp"

#define MG_HASH_BIN_LEN     32
#define MG_HASH_HEX_LEN     64
#define MG_HASH_STR_SIZE    65
#define MG_MAX_PATH         1024
#define MG_IO_CHUNK_SIZE    4096

typedef enum {
    MG_OK = 0,
    MG_ERR_INVALID_ARG = -1,
    MG_ERR_NOT_REPO = -2,
    MG_ERR_EXISTS = -3,
    MG_ERR_NOT_FOUND = -4,
    MG_ERR_IO = -5,
    MG_ERR_CORRUPT = -6,
    MG_ERR_NOMEM = -7,
    MG_ERR_CONFLICT = -8,
    MG_ERR_DIRTY = -9
} MgStatus;

const char *mg_status_str(MgStatus st);

/* Safe memory allocation helpers */
void *mg_malloc(size_t size);
void *mg_calloc(size_t count, size_t size);
void *mg_realloc(void *ptr, size_t size);
char *mg_strdup(const char *s);

/* Dynamic byte buffer */
typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} MgBuf;

void mg_buf_init(MgBuf *b);
void mg_buf_free(MgBuf *b);
bool mg_buf_append(MgBuf *b, const void *data, size_t len);
bool mg_buf_append_str(MgBuf *b, const char *s);
bool mg_buf_append_char(MgBuf *b, char c);
bool mg_buf_appendf(MgBuf *b, const char *fmt, ...);

/* Dynamic string list */
typedef struct {
    char **items;
    size_t count;
    size_t cap;
} MgStrList;

void mg_strlist_init(MgStrList *list);
void mg_strlist_free(MgStrList *list);
bool mg_strlist_push(MgStrList *list, const char *s);
void mg_strlist_sort(MgStrList *list);

/* Path & filesystem utilities */
void mg_path_normalize(char *path);
bool mg_path_is_safe_rel(const char *rel_path);
bool mg_path_join(char *out, size_t out_size, const char *a, const char *b);
bool mg_file_exists(const char *path);
bool mg_dir_exists(const char *path);
MgStatus mg_mkdir_p(const char *path);
MgStatus mg_mkdir_parent(const char *file_path);
MgStatus mg_file_stat(const char *path, uint64_t *size_out, uint64_t *mtime_out, bool *is_dir_out);
MgStatus mg_read_entire_file(const char *path, uint8_t **data_out, size_t *len_out);
MgStatus mg_write_file_atomic(const char *path, const void *data, size_t len);
MgStatus mg_remove_file(const char *path);
MgStatus mg_find_repo_root(const char *start_dir, char *root_out, size_t root_size);

/* Recursively collect all non-.minigit relative file paths under root_dir */
MgStatus mg_walk_working_tree(const char *root_dir, MgStrList *files_out);

#endif /* MINIGIT_COMMON_H */
