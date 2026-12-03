#include "common.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <process.h>
#include <windows.h>
#define mg_mkdir_single(p) _mkdir(p)
#define mg_getcwd(b, s) _getcwd(b, (int)(s))
#define mg_getpid() _getpid()
#else
#include <unistd.h>
#define mg_mkdir_single(p) mkdir((p), 0755)
#define mg_getcwd(b, s) getcwd(b, s)
#define mg_getpid() getpid()
#endif

const char *mg_status_str(MgStatus st) {
    switch (st) {
        case MG_OK:              return "OK";
        case MG_ERR_INVALID_ARG: return "Invalid argument";
        case MG_ERR_NOT_REPO:    return "Not a minigit repository";
        case MG_ERR_EXISTS:      return "Already exists";
        case MG_ERR_NOT_FOUND:   return "Not found";
        case MG_ERR_IO:          return "I/O error";
        case MG_ERR_CORRUPT:     return "Corrupt object or repository data";
        case MG_ERR_NOMEM:       return "Out of memory";
        case MG_ERR_CONFLICT:    return "Merge conflict";
        case MG_ERR_DIRTY:       return "Working tree has uncommitted changes";
        default:                 return "Unknown error";
    }
}

void *mg_malloc(size_t size) {
    return malloc(size ? size : 1);
}

void *mg_calloc(size_t count, size_t size) {
    return calloc(count ? count : 1, size ? size : 1);
}

void *mg_realloc(void *ptr, size_t size) {
    return realloc(ptr, size ? size : 1);
}

char *mg_strdup(const char *s) {
    if (!s) return NULL;
    size_t len = strlen(s);
    char *copy = (char *)malloc(len + 1);
    if (copy) memcpy(copy, s, len + 1);
    return copy;
}

void mg_buf_init(MgBuf *b) {
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void mg_buf_free(MgBuf *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static bool mg_buf_reserve(MgBuf *b, size_t extra) {
    size_t needed = b->len + extra + 1;
    if (needed <= b->cap) return true;
    size_t new_cap = b->cap ? b->cap * 2 : 256;
    while (new_cap < needed) {
        if (new_cap > SIZE_MAX / 2) {
            new_cap = needed;
            break;
        }
        new_cap *= 2;
    }
    uint8_t *p = (uint8_t *)realloc(b->data, new_cap);
    if (!p) return false;
    b->data = p;
    b->cap = new_cap;
    return true;
}

bool mg_buf_append(MgBuf *b, const void *data, size_t len) {
    if (len == 0) {
        if (!mg_buf_reserve(b, 0)) return false;
        b->data[b->len] = '\0';
        return true;
    }
    if (!mg_buf_reserve(b, len)) return false;
    memcpy(b->data + b->len, data, len);
    b->len += len;
    b->data[b->len] = '\0';
    return true;
}

bool mg_buf_append_str(MgBuf *b, const char *s) {
    if (!s) return true;
    return mg_buf_append(b, s, strlen(s));
}

bool mg_buf_append_char(MgBuf *b, char c) {
    return mg_buf_append(b, &c, 1);
}

bool mg_buf_appendf(MgBuf *b, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        va_end(ap2);
        return false;
    }
    if (!mg_buf_reserve(b, (size_t)n)) {
        va_end(ap2);
        return false;
    }
    vsnprintf((char *)(b->data + b->len), (size_t)n + 1, fmt, ap2);
    va_end(ap2);
    b->len += (size_t)n;
    return true;
}

void mg_strlist_init(MgStrList *list) {
    list->items = NULL;
    list->count = 0;
    list->cap = 0;
}

void mg_strlist_free(MgStrList *list) {
    for (size_t i = 0; i < list->count; i++) {
        free(list->items[i]);
    }
    free(list->items);
    list->items = NULL;
    list->count = 0;
    list->cap = 0;
}

bool mg_strlist_push(MgStrList *list, const char *s) {
    if (list->count == list->cap) {
        size_t new_cap = list->cap ? list->cap * 2 : 16;
        char **p = (char **)realloc(list->items, new_cap * sizeof(char *));
        if (!p) return false;
        list->items = p;
        list->cap = new_cap;
    }
    char *copy = mg_strdup(s);
    if (!copy) return false;
    list->items[list->count++] = copy;
    return true;
}

static int cmp_str_ptr(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

void mg_strlist_sort(MgStrList *list) {
    if (list->count > 1) {
        qsort(list->items, list->count, sizeof(char *), cmp_str_ptr);
    }
}

void mg_path_normalize(char *path) {
    if (!path) return;
    /* Convert backslashes to forward slashes and collapse consecutive slashes */
    char *dst = path;
    char prev = '\0';
    for (const char *src = path; *src; src++) {
        char c = (*src == '\\') ? '/' : *src;
        if (c == '/' && prev == '/') continue;
        *dst++ = c;
        prev = c;
    }
    *dst = '\0';

    /* Strip leading "./" */
    while (strncmp(path, "./", 2) == 0) {
        memmove(path, path + 2, strlen(path + 2) + 1);
    }

    /* Strip trailing '/' unless root "/" or "C:/" */
    size_t len = strlen(path);
    while (len > 1 && path[len - 1] == '/') {
        if (len == 3 && isalpha((unsigned char)path[0]) && path[1] == ':') {
            break;
        }
        path[--len] = '\0';
    }
}

bool mg_path_is_safe_rel(const char *rel_path) {
    if (!rel_path || rel_path[0] == '\0') return false;
    if (rel_path[0] == '/' || rel_path[0] == '\\') return false;
    if (isalpha((unsigned char)rel_path[0]) && rel_path[1] == ':') return false;

    const char *p = rel_path;
    while (*p) {
        const char *slash = strchr(p, '/');
        size_t seg_len = slash ? (size_t)(slash - p) : strlen(p);
        if (seg_len == 0) return false;
        if (seg_len == 1 && p[0] == '.') return false;
        if (seg_len == 2 && p[0] == '.' && p[1] == '.') return false;
        if (p == rel_path && seg_len == strlen(MINIGIT_DIR) &&
            strncmp(p, MINIGIT_DIR, seg_len) == 0) {
            return false;
        }
        if (!slash) break;
        p = slash + 1;
    }
    return true;
}

bool mg_path_join(char *out, size_t out_size, const char *a, const char *b) {
    if (!out || out_size == 0 || !a || !b) return false;
    size_t alen = strlen(a);
    bool need_slash = (alen > 0 && a[alen - 1] != '/' && a[alen - 1] != '\\');
    int n = snprintf(out, out_size, "%s%s%s", a, need_slash ? "/" : "", b);
    if (n < 0 || (size_t)n >= out_size) return false;
    mg_path_normalize(out);
    return true;
}

MgStatus mg_file_stat(const char *path, uint64_t *size_out, uint64_t *mtime_out, bool *is_dir_out) {
    struct stat st;
    if (stat(path, &st) != 0) {
        return (errno == ENOENT) ? MG_ERR_NOT_FOUND : MG_ERR_IO;
    }
    if (size_out) *size_out = (uint64_t)st.st_size;
    if (mtime_out) *mtime_out = (uint64_t)st.st_mtime;
    if (is_dir_out) *is_dir_out = S_ISDIR(st.st_mode);
    return MG_OK;
}

bool mg_file_exists(const char *path) {
    bool is_dir = false;
    if (mg_file_stat(path, NULL, NULL, &is_dir) != MG_OK) return false;
    return !is_dir;
}

bool mg_dir_exists(const char *path) {
    bool is_dir = false;
    if (mg_file_stat(path, NULL, NULL, &is_dir) != MG_OK) return false;
    return is_dir;
}

MgStatus mg_mkdir_p(const char *path) {
    if (!path || !*path) return MG_ERR_INVALID_ARG;
    char tmp[MG_MAX_PATH];
    if (strlen(path) >= sizeof(tmp)) return MG_ERR_INVALID_ARG;
    strcpy(tmp, path);
    mg_path_normalize(tmp);

    if (mg_dir_exists(tmp)) return MG_OK;

    char *p = tmp;
    /* Skip Windows drive prefix "C:/" or leading '/' */
    if (isalpha((unsigned char)p[0]) && p[1] == ':' && p[2] == '/') {
        p += 3;
    } else if (p[0] == '/') {
        p += 1;
    }

    for (; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            if (tmp[0] != '\0' && !mg_dir_exists(tmp)) {
                if (mg_mkdir_single(tmp) != 0 && errno != EEXIST) {
                    return MG_ERR_IO;
                }
            }
            *p = '/';
        }
    }
    if (!mg_dir_exists(tmp)) {
        if (mg_mkdir_single(tmp) != 0 && errno != EEXIST) {
            return MG_ERR_IO;
        }
    }
    return MG_OK;
}

MgStatus mg_mkdir_parent(const char *file_path) {
    if (!file_path) return MG_ERR_INVALID_ARG;
    char tmp[MG_MAX_PATH];
    if (strlen(file_path) >= sizeof(tmp)) return MG_ERR_INVALID_ARG;
    strcpy(tmp, file_path);
    mg_path_normalize(tmp);
    char *slash = strrchr(tmp, '/');
    if (!slash) return MG_OK;
    *slash = '\0';
    if (tmp[0] == '\0') return MG_OK;
    return mg_mkdir_p(tmp);
}

MgStatus mg_read_entire_file(const char *path, uint8_t **data_out, size_t *len_out) {
    uint64_t fsize = 0;
    bool is_dir = false;
    MgStatus st = mg_file_stat(path, &fsize, NULL, &is_dir);
    if (st != MG_OK) return st;
    if (is_dir) return MG_ERR_INVALID_ARG;
    if (fsize > SIZE_MAX - 1) return MG_ERR_NOMEM;

    FILE *fp = fopen(path, "rb");
    if (!fp) return MG_ERR_IO;

    size_t sz = (size_t)fsize;
    uint8_t *buf = (uint8_t *)malloc(sz + 1);
    if (!buf) {
        fclose(fp);
        return MG_ERR_NOMEM;
    }

    size_t total = 0;
    while (total < sz) {
        size_t n = fread(buf + total, 1, sz - total, fp);
        if (n == 0) {
            if (ferror(fp)) {
                free(buf);
                fclose(fp);
                return MG_ERR_IO;
            }
            break;
        }
        total += n;
    }
    fclose(fp);
    buf[total] = '\0';
    *data_out = buf;
    if (len_out) *len_out = total;
    return MG_OK;
}

MgStatus mg_write_file_atomic(const char *path, const void *data, size_t len) {
    MgStatus st = mg_mkdir_parent(path);
    if (st != MG_OK) return st;

    char tmp_path[MG_MAX_PATH];
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%d", path, (int)mg_getpid());
    if (n < 0 || (size_t)n >= sizeof(tmp_path)) return MG_ERR_INVALID_ARG;

    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) return MG_ERR_IO;

    const uint8_t *bytes = (const uint8_t *)data;
    size_t written = 0;
    while (written < len) {
        size_t chunk = len - written;
        if (chunk > MG_IO_CHUNK_SIZE) chunk = MG_IO_CHUNK_SIZE;
        size_t w = fwrite(bytes + written, 1, chunk, fp);
        if (w != chunk) {
            fclose(fp);
            remove(tmp_path);
            return MG_ERR_IO;
        }
        written += w;
    }

    if (fflush(fp) != 0 || fclose(fp) != 0) {
        remove(tmp_path);
        return MG_ERR_IO;
    }

#ifdef _WIN32
    if (!MoveFileExA(tmp_path, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        remove(tmp_path);
        return MG_ERR_IO;
    }
#else
    if (rename(tmp_path, path) != 0) {
        remove(tmp_path);
        return MG_ERR_IO;
    }
#endif
    return MG_OK;
}

MgStatus mg_remove_file(const char *path) {
    if (remove(path) == 0) return MG_OK;
    return (errno == ENOENT) ? MG_ERR_NOT_FOUND : MG_ERR_IO;
}

MgStatus mg_find_repo_root(const char *start_dir, char *root_out, size_t root_size) {
    char cur[MG_MAX_PATH];
    if (start_dir && start_dir[0]) {
        if (strlen(start_dir) >= sizeof(cur)) return MG_ERR_INVALID_ARG;
        strcpy(cur, start_dir);
    } else {
        if (!mg_getcwd(cur, sizeof(cur))) return MG_ERR_IO;
    }
    mg_path_normalize(cur);

    for (;;) {
        char candidate[MG_MAX_PATH];
        if (!mg_path_join(candidate, sizeof(candidate), cur, MINIGIT_DIR)) {
            return MG_ERR_INVALID_ARG;
        }
        if (mg_dir_exists(candidate)) {
            if (strlen(cur) >= root_size) return MG_ERR_INVALID_ARG;
            strcpy(root_out, cur);
            return MG_OK;
        }

        char *slash = strrchr(cur, '/');
        if (!slash) break;
        /* Stop at filesystem root ("/" or "C:/") */
        if (slash == cur) {
            cur[1] = '\0';
            if (!mg_path_join(candidate, sizeof(candidate), cur, MINIGIT_DIR)) break;
            if (mg_dir_exists(candidate)) {
                if (strlen(cur) >= root_size) return MG_ERR_INVALID_ARG;
                strcpy(root_out, cur);
                return MG_OK;
            }
            break;
        }
        if (isalpha((unsigned char)cur[0]) && cur[1] == ':' && slash == cur + 2) {
            cur[3] = '\0';
            if (!mg_path_join(candidate, sizeof(candidate), cur, MINIGIT_DIR)) break;
            if (mg_dir_exists(candidate)) {
                if (strlen(cur) >= root_size) return MG_ERR_INVALID_ARG;
                strcpy(root_out, cur);
                return MG_OK;
            }
            break;
        }
        *slash = '\0';
    }
    return MG_ERR_NOT_REPO;
}

static MgStatus walk_dir_rec(const char *root_dir, const char *rel_prefix, MgStrList *files_out) {
    char dir_path[MG_MAX_PATH];
    if (rel_prefix[0] == '\0') {
        if (strlen(root_dir) >= sizeof(dir_path)) return MG_ERR_INVALID_ARG;
        strcpy(dir_path, root_dir);
    } else {
        if (!mg_path_join(dir_path, sizeof(dir_path), root_dir, rel_prefix)) {
            return MG_ERR_INVALID_ARG;
        }
    }

    DIR *d = opendir(dir_path);
    if (!d) return MG_ERR_IO;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        if (rel_prefix[0] == '\0' && strcmp(ent->d_name, MINIGIT_DIR) == 0) continue;

        char rel_child[MG_MAX_PATH];
        if (rel_prefix[0] == '\0') {
            if (strlen(ent->d_name) >= sizeof(rel_child)) {
                closedir(d);
                return MG_ERR_INVALID_ARG;
            }
            strcpy(rel_child, ent->d_name);
        } else {
            if (!mg_path_join(rel_child, sizeof(rel_child), rel_prefix, ent->d_name)) {
                closedir(d);
                return MG_ERR_INVALID_ARG;
            }
        }

        char full_child[MG_MAX_PATH];
        if (!mg_path_join(full_child, sizeof(full_child), root_dir, rel_child)) {
            closedir(d);
            return MG_ERR_INVALID_ARG;
        }

        bool is_dir = false;
        if (mg_file_stat(full_child, NULL, NULL, &is_dir) != MG_OK) continue;

        if (is_dir) {
            MgStatus st = walk_dir_rec(root_dir, rel_child, files_out);
            if (st != MG_OK) {
                closedir(d);
                return st;
            }
        } else {
            if (!mg_strlist_push(files_out, rel_child)) {
                closedir(d);
                return MG_ERR_NOMEM;
            }
        }
    }

    closedir(d);
    return MG_OK;
}

MgStatus mg_walk_working_tree(const char *root_dir, MgStrList *files_out) {
    MgStatus st = walk_dir_rec(root_dir, "", files_out);
    if (st == MG_OK) {
        mg_strlist_sort(files_out);
    }
    return st;
}
