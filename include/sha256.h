#ifndef MINIGIT_SHA256_H
#define MINIGIT_SHA256_H

#include "common.h"

typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    uint8_t data[64];
    size_t datalen;
} MgSha256Ctx;

void mg_sha256_init(MgSha256Ctx *ctx);
void mg_sha256_update(MgSha256Ctx *ctx, const uint8_t *data, size_t len);
void mg_sha256_final(MgSha256Ctx *ctx, uint8_t digest[MG_HASH_BIN_LEN]);

void mg_sha256_to_hex(const uint8_t digest[MG_HASH_BIN_LEN], char hex_out[MG_HASH_STR_SIZE]);
bool mg_hex_is_valid_hash(const char *hex);

/* One-shot buffer hash */
void mg_sha256_bytes(const void *data, size_t len, char hex_out[MG_HASH_STR_SIZE]);

/* Streamed object hash: hashes "<type> <size>\0" + file contents in 4 KB chunks */
MgStatus mg_sha256_hash_file_object(const char *file_path, const char *obj_type,
                                    uint64_t *size_out, char hex_out[MG_HASH_STR_SIZE]);

/* One-shot object hash for in-memory buffers: "<type> <size>\0" + data */
void mg_sha256_hash_mem_object(const char *obj_type, const void *data, size_t len,
                               char hex_out[MG_HASH_STR_SIZE]);

#endif /* MINIGIT_SHA256_H */
