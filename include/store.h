#ifndef MINIGIT_STORE_H
#define MINIGIT_STORE_H

#include "common.h"

typedef enum {
    MG_OBJ_BLOB = 1,
    MG_OBJ_TREE = 2,
    MG_OBJ_COMMIT = 3
} MgObjType;

const char *mg_obj_type_str(MgObjType type);
bool mg_obj_type_parse(const char *s, MgObjType *out);

/* Build object path: <repo_root>/.minigit/objects/<2hex>/<62hex> */
bool mg_store_object_path(const char *repo_root, const char *hash, char *out, size_t out_size);

bool mg_store_exists(const char *repo_root, const char *hash);

/* Streamed blob write (4 KB chunks, O(1) RAM, deduplicated) */
MgStatus mg_store_write_blob_file(const char *repo_root, const char *src_path,
                                  char hash_out[MG_HASH_STR_SIZE], uint64_t *size_out);

/* In-memory object write (tree, commit, or small blob), deduplicated */
MgStatus mg_store_write_object_mem(const char *repo_root, MgObjType type,
                                   const void *data, size_t len,
                                   char hash_out[MG_HASH_STR_SIZE]);

/* Read object payload (strips "<type> <size>\0" header) and verifies size & SHA-256 */
MgStatus mg_store_read_object(const char *repo_root, const char *hash,
                              MgObjType *type_out, uint8_t **data_out, size_t *len_out);

/* Read only object type and uncompressed payload size without loading payload into RAM */
MgStatus mg_store_stat_object(const char *repo_root, const char *hash,
                              MgObjType *type_out, uint64_t *size_out);

/* Streamed blob restore to working directory file (4 KB chunks, atomic replace) */
MgStatus mg_store_write_blob_to_file(const char *repo_root, const char *hash, const char *dest_path);

/* Enumerate all object hashes in .minigit/objects */
MgStatus mg_store_list_objects(const char *repo_root, MgStrList *hashes_out);

#endif /* MINIGIT_STORE_H */
