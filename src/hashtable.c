#include "hashtable.h"

#include <stdlib.h>
#include <string.h>

#define FNV1A_OFFSET_BASIS 14695981039346656037ULL
#define FNV1A_PRIME        1099511628211ULL

uint64_t mg_fnv1a_64(const void *data, size_t len) {
    const uint8_t *bytes = (const uint8_t *)data;
    uint64_t h = FNV1A_OFFSET_BASIS;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)bytes[i];
        h *= FNV1A_PRIME;
    }
    return h;
}

uint64_t mg_fnv1a_64_str(const char *s) {
    if (!s) return FNV1A_OFFSET_BASIS;
    uint64_t h = FNV1A_OFFSET_BASIS;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint64_t)(*p);
        h *= FNV1A_PRIME;
    }
    return h;
}

static size_t next_pow2(size_t n) {
    size_t p = 16;
    while (p < n) {
        if (p > SIZE_MAX / 2) return n;
        p *= 2;
    }
    return p;
}

bool mg_ht_init(MgHashTable *ht, size_t initial_cap, MgHTFreeFn value_free) {
    size_t cap = next_pow2(initial_cap);
    ht->buckets = (MgHTEntry **)calloc(cap, sizeof(MgHTEntry *));
    if (!ht->buckets) return false;
    ht->capacity = cap;
    ht->count = 0;
    ht->value_free = value_free;
    return true;
}

void mg_ht_clear(MgHashTable *ht) {
    if (!ht || !ht->buckets) return;
    for (size_t i = 0; i < ht->capacity; i++) {
        MgHTEntry *e = ht->buckets[i];
        while (e) {
            MgHTEntry *next = e->next;
            free(e->key);
            if (ht->value_free && e->value) {
                ht->value_free(e->value);
            }
            free(e);
            e = next;
        }
        ht->buckets[i] = NULL;
    }
    ht->count = 0;
}

void mg_ht_free(MgHashTable *ht) {
    if (!ht) return;
    mg_ht_clear(ht);
    free(ht->buckets);
    ht->buckets = NULL;
    ht->capacity = 0;
}

static bool mg_ht_rehash(MgHashTable *ht, size_t new_cap) {
    MgHTEntry **new_buckets = (MgHTEntry **)calloc(new_cap, sizeof(MgHTEntry *));
    if (!new_buckets) return false;

    size_t mask = new_cap - 1;
    for (size_t i = 0; i < ht->capacity; i++) {
        MgHTEntry *e = ht->buckets[i];
        while (e) {
            MgHTEntry *next = e->next;
            size_t idx = (size_t)(e->hash & mask);
            e->next = new_buckets[idx];
            new_buckets[idx] = e;
            e = next;
        }
    }

    free(ht->buckets);
    ht->buckets = new_buckets;
    ht->capacity = new_cap;
    return true;
}

bool mg_ht_set(MgHashTable *ht, const char *key, void *value, void **old_value_out) {
    if (!ht || !key) return false;

    if ((ht->count + 1) * 4 > ht->capacity * 3) {
        if (ht->capacity <= SIZE_MAX / 2) {
            if (!mg_ht_rehash(ht, ht->capacity * 2)) return false;
        }
    }

    uint64_t h = mg_fnv1a_64_str(key);
    size_t idx = (size_t)(h & (ht->capacity - 1));

    for (MgHTEntry *e = ht->buckets[idx]; e != NULL; e = e->next) {
        if (e->hash == h && strcmp(e->key, key) == 0) {
            if (old_value_out) {
                *old_value_out = e->value;
            } else if (ht->value_free && e->value) {
                ht->value_free(e->value);
            }
            e->value = value;
            return true;
        }
    }

    MgHTEntry *node = (MgHTEntry *)malloc(sizeof(MgHTEntry));
    if (!node) return false;
    node->key = mg_strdup(key);
    if (!node->key) {
        free(node);
        return false;
    }
    node->hash = h;
    node->value = value;
    node->next = ht->buckets[idx];
    ht->buckets[idx] = node;
    ht->count++;
    if (old_value_out) *old_value_out = NULL;
    return true;
}

void *mg_ht_get(const MgHashTable *ht, const char *key) {
    if (!ht || !ht->buckets || !key) return NULL;
    uint64_t h = mg_fnv1a_64_str(key);
    size_t idx = (size_t)(h & (ht->capacity - 1));
    for (MgHTEntry *e = ht->buckets[idx]; e != NULL; e = e->next) {
        if (e->hash == h && strcmp(e->key, key) == 0) {
            return e->value;
        }
    }
    return NULL;
}

bool mg_ht_contains(const MgHashTable *ht, const char *key) {
    if (!ht || !ht->buckets || !key) return false;
    uint64_t h = mg_fnv1a_64_str(key);
    size_t idx = (size_t)(h & (ht->capacity - 1));
    for (MgHTEntry *e = ht->buckets[idx]; e != NULL; e = e->next) {
        if (e->hash == h && strcmp(e->key, key) == 0) {
            return true;
        }
    }
    return false;
}

bool mg_ht_remove(MgHashTable *ht, const char *key) {
    if (!ht || !ht->buckets || !key) return false;
    uint64_t h = mg_fnv1a_64_str(key);
    size_t idx = (size_t)(h & (ht->capacity - 1));
    MgHTEntry **pp = &ht->buckets[idx];
    while (*pp) {
        MgHTEntry *e = *pp;
        if (e->hash == h && strcmp(e->key, key) == 0) {
            *pp = e->next;
            free(e->key);
            if (ht->value_free && e->value) {
                ht->value_free(e->value);
            }
            free(e);
            ht->count--;
            return true;
        }
        pp = &e->next;
    }
    return false;
}

void mg_ht_iter_init(MgHTIter *it, const MgHashTable *ht) {
    it->ht = ht;
    it->bucket_idx = 0;
    it->entry = NULL;
}

bool mg_ht_iter_next(MgHTIter *it, const char **key_out, void **value_out) {
    if (!it || !it->ht || !it->ht->buckets) return false;
    if (it->entry) {
        it->entry = it->entry->next;
    }
    while (!it->entry && it->bucket_idx < it->ht->capacity) {
        it->entry = it->ht->buckets[it->bucket_idx++];
    }
    if (!it->entry) return false;
    if (key_out) *key_out = it->entry->key;
    if (value_out) *value_out = it->entry->value;
    return true;
}
