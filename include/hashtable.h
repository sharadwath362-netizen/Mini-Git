#ifndef MINIGIT_HASHTABLE_H
#define MINIGIT_HASHTABLE_H

#include "common.h"

/*
 * FNV-1a 64-bit Chained Hash Table
 * Keys are NUL-terminated strings (copied internally).
 * Values are opaque void* pointers (optionally freed via value_free callback).
 */

typedef void (*MgHTFreeFn)(void *value);

typedef struct MgHTEntry {
    char *key;
    uint64_t hash;
    void *value;
    struct MgHTEntry *next;
} MgHTEntry;

typedef struct {
    MgHTEntry **buckets;
    size_t capacity;
    size_t count;
    MgHTFreeFn value_free;
} MgHashTable;

typedef struct {
    const MgHashTable *ht;
    size_t bucket_idx;
    MgHTEntry *entry;
} MgHTIter;

uint64_t mg_fnv1a_64(const void *data, size_t len);
uint64_t mg_fnv1a_64_str(const char *s);

bool mg_ht_init(MgHashTable *ht, size_t initial_cap, MgHTFreeFn value_free);
void mg_ht_free(MgHashTable *ht);
void mg_ht_clear(MgHashTable *ht);

/* Insert or replace key. Returns true on success; if replaced and old_value_out != NULL,
 * passes old value out instead of calling value_free. */
bool mg_ht_set(MgHashTable *ht, const char *key, void *value, void **old_value_out);
void *mg_ht_get(const MgHashTable *ht, const char *key);
bool mg_ht_contains(const MgHashTable *ht, const char *key);
bool mg_ht_remove(MgHashTable *ht, const char *key);

void mg_ht_iter_init(MgHTIter *it, const MgHashTable *ht);
bool mg_ht_iter_next(MgHTIter *it, const char **key_out, void **value_out);

#endif /* MINIGIT_HASHTABLE_H */
