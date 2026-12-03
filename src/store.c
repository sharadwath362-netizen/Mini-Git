#include "store.h"
#include "sha256.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#define mg_getpid() _getpid()
#else
#include <unistd.h>
#define mg_getpid() getpid()
#endif

const char *mg_obj_type_str(MgObjType type) {
    switch (type) {
        case MG_OBJ_BLOB:   return "blob";
        case MG_OBJ_TREE:   return "tree";
        case MG_OBJ_COMMIT: return "commit";
        default:            return "unknown";
    }
}

bool mg_obj_type_parse(const char *s, MgObjType *out) {
    if (!s || !out) return false;
    if (strcmp(s, "blob") == 0)   { *out = MG_OBJ_BLOB; return true; }
    if (strcmp(s, "tree") == 0)   { *out = MG_OBJ_TREE; return true; }
    if (strcmp(s, "commit") == 0) { *out = MG_OBJ_COMMIT; return true; }
    return false;
}

bool mg_store_object_path(const char *repo_root, const char *hash, char *out, size_t out_size) {
    if (!repo_root || !mg_hex_is_valid_hash(hash)) return false;
    int n = snprintf(out, out_size, "%s/%s/%.2s/%s",
                     repo_root, MINIGIT_OBJECTS_DIR, hash, hash + 2);
    if (n < 0 || (size_t)n >= out_size) return false;
    mg_path_normalize(out);
    return true;
}

bool mg_store_exists(const char *repo_root, const char *hash) {
    char obj_path[MG_MAX_PATH];
    if (!mg_store_object_path(repo_root, hash, obj_path, sizeof(obj_path))) return false;
    return mg_file_exists(obj_path);
}

static MgStatus atomic_move_file(const char *tmp_path, const char *dest_path) {
    MgStatus st = mg_mkdir_parent(dest_path);
    if (st != MG_OK) return st;
#ifdef _WIN32
    if (!MoveFileExA(tmp_path, dest_path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return MG_ERR_IO;
    }
#else
    if (rename(tmp_path, dest_path) != 0) {
        return MG_ERR_IO;
    }
#endif
    return MG_OK;
}

MgStatus mg_store_write_blob_file(const char *repo_root, const char *src_path,
                                  char hash_out[MG_HASH_STR_SIZE], uint64_t *size_out) {
    uint64_t fsize = 0;
    MgStatus st = mg_sha256_hash_file_object(src_path, "blob", &fsize, hash_out);
    if (st != MG_OK) return st;
    if (size_out) *size_out = fsize;

    /* Content-addressable deduplication: skip disk write if already stored */
    if (mg_store_exists(repo_root, hash_out)) {
        return MG_OK;
    }

    char obj_path[MG_MAX_PATH];
    if (!mg_store_object_path(repo_root, hash_out, obj_path, sizeof(obj_path))) {
        return MG_ERR_INVALID_ARG;
    }

    char tmp_path[MG_MAX_PATH];
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s/%s/obj_%d_%s.tmp",
                     repo_root, MINIGIT_TMP_DIR, (int)mg_getpid(), hash_out);
    if (n < 0 || (size_t)n >= sizeof(tmp_path)) return MG_ERR_INVALID_ARG;
    mg_path_normalize(tmp_path);

    st = mg_mkdir_parent(tmp_path);
    if (st != MG_OK) return st;

    FILE *in = fopen(src_path, "rb");
    if (!in) return MG_ERR_IO;

    FILE *out = fopen(tmp_path, "wb");
    if (!out) {
        fclose(in);
        return MG_ERR_IO;
    }

    char header[64];
    int hlen = snprintf(header, sizeof(header), "blob %" PRIu64, (uint64_t)fsize);
    if (fwrite(header, 1, (size_t)hlen + 1, out) != (size_t)hlen + 1) {
        fclose(in);
        fclose(out);
        remove(tmp_path);
        return MG_ERR_IO;
    }

    uint8_t chunk[MG_IO_CHUNK_SIZE];
    for (;;) {
        size_t r = fread(chunk, 1, sizeof(chunk), in);
        if (r > 0) {
            if (fwrite(chunk, 1, r, out) != r) {
                fclose(in);
                fclose(out);
                remove(tmp_path);
                return MG_ERR_IO;
            }
        }
        if (r < sizeof(chunk)) {
            if (ferror(in)) {
                fclose(in);
                fclose(out);
                remove(tmp_path);
                return MG_ERR_IO;
            }
            break;
        }
    }

    fclose(in);
    if (fflush(out) != 0 || fclose(out) != 0) {
        remove(tmp_path);
        return MG_ERR_IO;
    }

    st = atomic_move_file(tmp_path, obj_path);
    if (st != MG_OK) {
        remove(tmp_path);
        return st;
    }
    return MG_OK;
}

MgStatus mg_store_write_object_mem(const char *repo_root, MgObjType type,
                                   const void *data, size_t len,
                                   char hash_out[MG_HASH_STR_SIZE]) {
    const char *type_str = mg_obj_type_str(type);
    mg_sha256_hash_mem_object(type_str, data, len, hash_out);

    if (mg_store_exists(repo_root, hash_out)) {
        return MG_OK;
    }

    char obj_path[MG_MAX_PATH];
    if (!mg_store_object_path(repo_root, hash_out, obj_path, sizeof(obj_path))) {
        return MG_ERR_INVALID_ARG;
    }

    char header[64];
    int hlen = snprintf(header, sizeof(header), "%s %" PRIu64, type_str, (uint64_t)len);
    size_t hdr_bytes = (size_t)hlen + 1;

    MgBuf full;
    mg_buf_init(&full);
    if (!mg_buf_append(&full, header, hdr_bytes) ||
        (len > 0 && !mg_buf_append(&full, data, len))) {
        mg_buf_free(&full);
        return MG_ERR_NOMEM;
    }

    MgStatus st = mg_write_file_atomic(obj_path, full.data, full.len);
    mg_buf_free(&full);
    return st;
}

MgStatus mg_store_read_object(const char *repo_root, const char *hash,
                              MgObjType *type_out, uint8_t **data_out, size_t *len_out) {
    char obj_path[MG_MAX_PATH];
    if (!mg_store_object_path(repo_root, hash, obj_path, sizeof(obj_path))) {
        return MG_ERR_INVALID_ARG;
    }

    uint8_t *raw = NULL;
    size_t raw_len = 0;
    MgStatus st = mg_read_entire_file(obj_path, &raw, &raw_len);
    if (st != MG_OK) return st;

    uint8_t *nul = (uint8_t *)memchr(raw, '\0', raw_len);
    if (!nul) {
        free(raw);
        return MG_ERR_CORRUPT;
    }

    size_t hdr_len = (size_t)(nul - raw);
    if (hdr_len >= 64) {
        free(raw);
        return MG_ERR_CORRUPT;
    }

    char hdr[64];
    memcpy(hdr, raw, hdr_len);
    hdr[hdr_len] = '\0';

    char *space = strchr(hdr, ' ');
    if (!space) {
        free(raw);
        return MG_ERR_CORRUPT;
    }
    *space = '\0';

    MgObjType obj_type;
    if (!mg_obj_type_parse(hdr, &obj_type)) {
        free(raw);
        return MG_ERR_CORRUPT;
    }

    char *endp = NULL;
    unsigned long long expected_sz = strtoull(space + 1, &endp, 10);
    if (!endp || *endp != '\0') {
        free(raw);
        return MG_ERR_CORRUPT;
    }

    size_t payload_offset = hdr_len + 1;
    size_t payload_len = raw_len - payload_offset;
    if ((unsigned long long)payload_len != expected_sz) {
        free(raw);
        return MG_ERR_CORRUPT;
    }

    /* Verify SHA-256 integrity */
    char computed[MG_HASH_STR_SIZE];
    mg_sha256_bytes(raw, raw_len, computed);
    if (strcmp(computed, hash) != 0) {
        free(raw);
        return MG_ERR_CORRUPT;
    }

    uint8_t *payload = (uint8_t *)malloc(payload_len + 1);
    if (!payload) {
        free(raw);
        return MG_ERR_NOMEM;
    }
    if (payload_len > 0) {
        memcpy(payload, raw + payload_offset, payload_len);
    }
    payload[payload_len] = '\0';
    free(raw);

    if (type_out) *type_out = obj_type;
    *data_out = payload;
    if (len_out) *len_out = payload_len;
    return MG_OK;
}

MgStatus mg_store_stat_object(const char *repo_root, const char *hash,
                              MgObjType *type_out, uint64_t *size_out) {
    char obj_path[MG_MAX_PATH];
    if (!mg_store_object_path(repo_root, hash, obj_path, sizeof(obj_path))) {
        return MG_ERR_INVALID_ARG;
    }
    FILE *fp = fopen(obj_path, "rb");
    if (!fp) return MG_ERR_NOT_FOUND;

    char hdr[64];
    size_t i = 0;
    int c;
    while (i < sizeof(hdr) - 1 && (c = fgetc(fp)) != EOF && c != '\0') {
        hdr[i++] = (char)c;
    }
    fclose(fp);
    if (c != '\0') return MG_ERR_CORRUPT;
    hdr[i] = '\0';

    char *space = strchr(hdr, ' ');
    if (!space) return MG_ERR_CORRUPT;
    *space = '\0';

    MgObjType t;
    if (!mg_obj_type_parse(hdr, &t)) return MG_ERR_CORRUPT;

    char *endp = NULL;
    unsigned long long sz = strtoull(space + 1, &endp, 10);
    if (!endp || *endp != '\0') return MG_ERR_CORRUPT;

    if (type_out) *type_out = t;
    if (size_out) *size_out = (uint64_t)sz;
    return MG_OK;
}

MgStatus mg_store_write_blob_to_file(const char *repo_root, const char *hash, const char *dest_path) {
    char obj_path[MG_MAX_PATH];
    if (!mg_store_object_path(repo_root, hash, obj_path, sizeof(obj_path))) {
        return MG_ERR_INVALID_ARG;
    }

    FILE *in = fopen(obj_path, "rb");
    if (!in) return MG_ERR_NOT_FOUND;

    char hdr[64];
    size_t i = 0;
    int c;
    while (i < sizeof(hdr) - 1 && (c = fgetc(in)) != EOF && c != '\0') {
        hdr[i++] = (char)c;
    }
    if (c != '\0') {
        fclose(in);
        return MG_ERR_CORRUPT;
    }
    hdr[i] = '\0';

    if (strncmp(hdr, "blob ", 5) != 0) {
        fclose(in);
        return MG_ERR_CORRUPT;
    }

    MgStatus st = mg_mkdir_parent(dest_path);
    if (st != MG_OK) {
        fclose(in);
        return st;
    }

    char tmp_path[MG_MAX_PATH];
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%d", dest_path, (int)mg_getpid());
    if (n < 0 || (size_t)n >= sizeof(tmp_path)) {
        fclose(in);
        return MG_ERR_INVALID_ARG;
    }

    FILE *out = fopen(tmp_path, "wb");
    if (!out) {
        fclose(in);
        return MG_ERR_IO;
    }

    uint8_t chunk[MG_IO_CHUNK_SIZE];
    for (;;) {
        size_t r = fread(chunk, 1, sizeof(chunk), in);
        if (r > 0) {
            if (fwrite(chunk, 1, r, out) != r) {
                fclose(in);
                fclose(out);
                remove(tmp_path);
                return MG_ERR_IO;
            }
        }
        if (r < sizeof(chunk)) {
            if (ferror(in)) {
                fclose(in);
                fclose(out);
                remove(tmp_path);
                return MG_ERR_IO;
            }
            break;
        }
    }

    fclose(in);
    if (fflush(out) != 0 || fclose(out) != 0) {
        remove(tmp_path);
        return MG_ERR_IO;
    }

    st = atomic_move_file(tmp_path, dest_path);
    if (st != MG_OK) {
        remove(tmp_path);
        return st;
    }
    return MG_OK;
}

MgStatus mg_store_list_objects(const char *repo_root, MgStrList *hashes_out) {
    char objects_dir[MG_MAX_PATH];
    if (!mg_path_join(objects_dir, sizeof(objects_dir), repo_root, MINIGIT_OBJECTS_DIR)) {
        return MG_ERR_INVALID_ARG;
    }
    DIR *d = opendir(objects_dir);
    if (!d) return MG_ERR_IO;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strlen(ent->d_name) != 2) continue;
        char sub_dir[MG_MAX_PATH];
        if (!mg_path_join(sub_dir, sizeof(sub_dir), objects_dir, ent->d_name)) continue;
        if (!mg_dir_exists(sub_dir)) continue;

        DIR *sd = opendir(sub_dir);
        if (!sd) continue;
        struct dirent *sent;
        while ((sent = readdir(sd)) != NULL) {
            if (strlen(sent->d_name) != 62) continue;
            char full_hash[MG_HASH_STR_SIZE];
            snprintf(full_hash, sizeof(full_hash), "%s%s", ent->d_name, sent->d_name);
            if (mg_hex_is_valid_hash(full_hash)) {
                mg_strlist_push(hashes_out, full_hash);
            }
        }
        closedir(sd);
    }
    closedir(d);
    mg_strlist_sort(hashes_out);
    return MG_OK;
}
