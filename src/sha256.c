#include "sha256.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define ROTR(a, b) (((a) >> (b)) | ((a) << (32 - (b))))
#define CH(x, y, z)  (((x) & (y)) ^ (~(x) & (z)))
#define MAJ(x, y, z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define EP0(x) (ROTR(x, 2) ^ ROTR(x, 13) ^ ROTR(x, 22))
#define EP1(x) (ROTR(x, 6) ^ ROTR(x, 11) ^ ROTR(x, 25))
#define SIG0(x) (ROTR(x, 7) ^ ROTR(x, 18) ^ ((x) >> 3))
#define SIG1(x) (ROTR(x, 17) ^ ROTR(x, 19) ^ ((x) >> 10))

static const uint32_t K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static void sha256_transform(MgSha256Ctx *ctx, const uint8_t data[64]) {
    uint32_t m[64];
    for (int i = 0, j = 0; i < 16; ++i, j += 4) {
        m[i] = ((uint32_t)data[j] << 24) |
               ((uint32_t)data[j + 1] << 16) |
               ((uint32_t)data[j + 2] << 8) |
               ((uint32_t)data[j + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        m[i] = SIG1(m[i - 2]) + m[i - 7] + SIG0(m[i - 15]) + m[i - 16];
    }

    uint32_t a = ctx->state[0];
    uint32_t b = ctx->state[1];
    uint32_t c = ctx->state[2];
    uint32_t d = ctx->state[3];
    uint32_t e = ctx->state[4];
    uint32_t f = ctx->state[5];
    uint32_t g = ctx->state[6];
    uint32_t h = ctx->state[7];

    for (int i = 0; i < 64; ++i) {
        uint32_t t1 = h + EP1(e) + CH(e, f, g) + K[i] + m[i];
        uint32_t t2 = EP0(a) + MAJ(a, b, c);
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

void mg_sha256_init(MgSha256Ctx *ctx) {
    ctx->datalen = 0;
    ctx->bitlen = 0;
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
}

void mg_sha256_update(MgSha256Ctx *ctx, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        ctx->data[ctx->datalen++] = data[i];
        if (ctx->datalen == 64) {
            sha256_transform(ctx, ctx->data);
            ctx->bitlen += 512;
            ctx->datalen = 0;
        }
    }
}

void mg_sha256_final(MgSha256Ctx *ctx, uint8_t digest[MG_HASH_BIN_LEN]) {
    size_t i = ctx->datalen;

    if (ctx->datalen < 56) {
        ctx->data[i++] = 0x80;
        while (i < 56) ctx->data[i++] = 0x00;
    } else {
        ctx->data[i++] = 0x80;
        while (i < 64) ctx->data[i++] = 0x00;
        sha256_transform(ctx, ctx->data);
        memset(ctx->data, 0, 56);
    }

    ctx->bitlen += (uint64_t)ctx->datalen * 8ULL;
    ctx->data[63] = (uint8_t)(ctx->bitlen);
    ctx->data[62] = (uint8_t)(ctx->bitlen >> 8);
    ctx->data[61] = (uint8_t)(ctx->bitlen >> 16);
    ctx->data[60] = (uint8_t)(ctx->bitlen >> 24);
    ctx->data[59] = (uint8_t)(ctx->bitlen >> 32);
    ctx->data[58] = (uint8_t)(ctx->bitlen >> 40);
    ctx->data[57] = (uint8_t)(ctx->bitlen >> 48);
    ctx->data[56] = (uint8_t)(ctx->bitlen >> 56);
    sha256_transform(ctx, ctx->data);

    for (i = 0; i < 8; ++i) {
        digest[i * 4 + 0] = (uint8_t)(ctx->state[i] >> 24);
        digest[i * 4 + 1] = (uint8_t)(ctx->state[i] >> 16);
        digest[i * 4 + 2] = (uint8_t)(ctx->state[i] >> 8);
        digest[i * 4 + 3] = (uint8_t)(ctx->state[i]);
    }
}

void mg_sha256_to_hex(const uint8_t digest[MG_HASH_BIN_LEN], char hex_out[MG_HASH_STR_SIZE]) {
    static const char hex_chars[] = "0123456789abcdef";
    for (int i = 0; i < MG_HASH_BIN_LEN; ++i) {
        hex_out[i * 2 + 0] = hex_chars[(digest[i] >> 4) & 0x0F];
        hex_out[i * 2 + 1] = hex_chars[digest[i] & 0x0F];
    }
    hex_out[MG_HASH_HEX_LEN] = '\0';
}

bool mg_hex_is_valid_hash(const char *hex) {
    if (!hex || strlen(hex) != MG_HASH_HEX_LEN) return false;
    for (int i = 0; i < MG_HASH_HEX_LEN; ++i) {
        char c = hex[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
            return false;
        }
    }
    return true;
}

void mg_sha256_bytes(const void *data, size_t len, char hex_out[MG_HASH_STR_SIZE]) {
    MgSha256Ctx ctx;
    uint8_t digest[MG_HASH_BIN_LEN];
    mg_sha256_init(&ctx);
    mg_sha256_update(&ctx, (const uint8_t *)data, len);
    mg_sha256_final(&ctx, digest);
    mg_sha256_to_hex(digest, hex_out);
}

void mg_sha256_hash_mem_object(const char *obj_type, const void *data, size_t len,
                               char hex_out[MG_HASH_STR_SIZE]) {
    char header[64];
    int hlen = snprintf(header, sizeof(header), "%s %" PRIu64, obj_type, (uint64_t)len);

    MgSha256Ctx ctx;
    uint8_t digest[MG_HASH_BIN_LEN];
    mg_sha256_init(&ctx);
    mg_sha256_update(&ctx, (const uint8_t *)header, (size_t)hlen + 1); /* includes '\0' */
    if (len > 0 && data) {
        mg_sha256_update(&ctx, (const uint8_t *)data, len);
    }
    mg_sha256_final(&ctx, digest);
    mg_sha256_to_hex(digest, hex_out);
}

MgStatus mg_sha256_hash_file_object(const char *file_path, const char *obj_type,
                                    uint64_t *size_out, char hex_out[MG_HASH_STR_SIZE]) {
    uint64_t fsize = 0;
    bool is_dir = false;
    MgStatus st = mg_file_stat(file_path, &fsize, NULL, &is_dir);
    if (st != MG_OK) return st;
    if (is_dir) return MG_ERR_INVALID_ARG;

    FILE *fp = fopen(file_path, "rb");
    if (!fp) return MG_ERR_IO;

    char header[64];
    int hlen = snprintf(header, sizeof(header), "%s %" PRIu64, obj_type, (uint64_t)fsize);

    MgSha256Ctx ctx;
    mg_sha256_init(&ctx);
    mg_sha256_update(&ctx, (const uint8_t *)header, (size_t)hlen + 1);

    uint8_t chunk[MG_IO_CHUNK_SIZE];
    uint64_t total = 0;
    for (;;) {
        size_t n = fread(chunk, 1, sizeof(chunk), fp);
        if (n > 0) {
            mg_sha256_update(&ctx, chunk, n);
            total += n;
        }
        if (n < sizeof(chunk)) {
            if (ferror(fp)) {
                fclose(fp);
                return MG_ERR_IO;
            }
            break;
        }
    }
    fclose(fp);

    if (total != fsize) return MG_ERR_IO;

    uint8_t digest[MG_HASH_BIN_LEN];
    mg_sha256_final(&ctx, digest);
    mg_sha256_to_hex(digest, hex_out);
    if (size_out) *size_out = total;
    return MG_OK;
}
