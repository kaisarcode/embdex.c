/**
 * libembdex.c - Embeddable vector database.
 * Stores caller-provided vectors in independent persistent collections.
 * No embedding model or text processing dependency.
 *
 * Author: KaisarCode
 * Website: https://kaisarcode.com
 * License: https://www.gnu.org/licenses/lgpl-3.0.html
 */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE
#endif
#include "libembdex.h"
#include "libhnsw.h"
#include "libkv.h"
#include "parson.h"
#include "libmmap.h"
#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <fcntl.h>
#ifdef _WIN32
#include <io.h>
#include <windows.h>
#else
#include <sys/stat.h>
#ifndef __EMSCRIPTEN__
#include <sys/file.h>
#endif
#include <unistd.h>
#endif
#ifndef KC_EMBDEX_VERSION
#error "KC_EMBDEX_VERSION must come from manifest.json"
#endif

/**
 * Return the message for an Embdex status.
 * @return Status message.
 */
const char *kc_embdex_strerror(int status)
{
    switch (status) {
        case KC_EMBDEX_OK: return "success";
        case KC_EMBDEX_EINVAL: return "invalid argument";
        case KC_EMBDEX_ENOMEM: return "out of memory";
        case KC_EMBDEX_EIO: return "file I/O error";
        case KC_EMBDEX_EFORMAT: return "invalid database";
        case KC_EMBDEX_EINDEX: return "vector index failed";
        case KC_EMBDEX_EUTF8: return "invalid UTF-8 text";
        case KC_EMBDEX_ECONFLICT: return "database changed; reopen before saving";
        default: return "unknown error";
    }
}

/**
 * Return the semantic version.
 * @return Borrowed SemVer string.
 */
const char *kc_embdex_version(void)
{
    return KC_EMBDEX_VERSION;
}

typedef struct {
    char *name;
    char *model;
    size_t dimension;
    int metric;
    uint64_t sequence;
    kc_kv_t *records;
    kc_hnsw_t *graph;
} kc_embdex_collection_t;

struct kc_embdex_db {
    kc_embdex_collection_t *collections;
    size_t count;
    unsigned char *snapshot;
    char *file_path;
    size_t file_size;
    uint64_t file_hash;
};

typedef struct {
    unsigned char *data;
    size_t size;
    size_t capacity;
} kc_embdex_buffer_t;

static const unsigned char kc_embdex_db_magic[8] = {
    'E', 'M', 'B', 'D', 'E', 'X', 'D', 'B'
};

/**
 * Read a portable 32-bit unsigned integer.
 * @param data Four serialized bytes.
 * @return Decoded number.
 */
static uint32_t kc_embdex_db_read32(const unsigned char *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
        ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

/**
 * Read a portable 64-bit unsigned integer.
 * @param data Eight serialized bytes.
 * @return Decoded number.
 */
static uint64_t kc_embdex_db_read64(const unsigned char *data)
{
    uint64_t value = 0;

    for (size_t i = 0; i < 8; i++)
        value |= (uint64_t)data[i] << (i * 8);
    return value;
}

/**
 * Write a portable 32-bit unsigned integer.
 * @param data Four destination bytes.
 * @param value Number to serialize.
 * @return None.
 */
static void kc_embdex_db_write32(unsigned char *data, uint32_t value)
{
    for (size_t i = 0; i < 4; i++)
        data[i] = (unsigned char)(value >> (8 * i));
}

/**
 * Write a portable 64-bit unsigned integer.
 * @param data Eight destination bytes.
 * @param value Number to serialize.
 * @return None.
 */
static void kc_embdex_db_write64(unsigned char *data, uint64_t value)
{
    for (size_t i = 0; i < 8; i++)
        data[i] = (unsigned char)(value >> (8 * i));
}

/**
 * Duplicate a NUL-terminated string.
 * @param value String to copy.
 * @return Owned copy, or NULL on allocation failure.
 */
static char *kc_embdex_db_copy(const char *value)
{
    size_t size = strlen(value) + 1;
    char *copy = (char *)malloc(size);

    if (copy != NULL) memcpy(copy, value, size);
    return copy;
}

/**
 * Find an existing semantic collection.
 * @param db Database handle.
 * @param name Collection name.
 * @return Borrowed collection or NULL.
 */
static kc_embdex_collection_t *kc_embdex_db_find(
    const kc_embdex_db_t *db, const char *name)
{
    for (size_t i = 0; i < db->count; i++)
        if (strcmp(db->collections[i].name, name) == 0)
            return &db->collections[i];
    return NULL;
}

/**
 * Identify metadata keys, which never represent ANN vector entries.
 * @param key Stored record key.
 * @return Nonzero for a metadata key.
 */
static int kc_embdex_db_is_meta(const char *key)
{
    return key[0] == 'm' && key[1] == ':';
}

/**
 * Allocate a metadata key for a logical ID.
 * @param id Logical record identifier.
 * @return Owned key or NULL on allocation failure.
 */
static char *kc_embdex_db_meta_key(const char *id)
{
    size_t size = strlen(id);
    char *key;

    if (size > SIZE_MAX - 3) return NULL;
    key = (char *)malloc(size + 3);
    if (key == NULL) return NULL;
    key[0] = 'm';
    key[1] = ':';
    memcpy(key + 2, id, size + 1);
    return key;
}

/**
 * Dispose of all resources owned by a collection.
 * @param collection Collection to release.
 * @return None.
 */
static void kc_embdex_db_release(kc_embdex_collection_t *collection)
{
    kc_kv_close(collection->records);
    kc_hnsw_close(collection->graph);
    free(collection->name);
    free(collection->model);
    memset(collection, 0, sizeof(*collection));
}

/**
 * Append bytes to one growable serialization buffer.
 * @param buffer Destination buffer.
 * @param data Bytes to append.
 * @param size Byte count.
 * @return Zero on success, nonzero on allocation or size failure.
 */
static int kc_embdex_db_append(kc_embdex_buffer_t *buffer,
    const void *data, size_t size)
{
    size_t capacity;
    unsigned char *next;

    if (size > SIZE_MAX - buffer->size) return 1;
    if (buffer->size + size > buffer->capacity) {
        capacity = buffer->capacity == 0 ? 128 : buffer->capacity;
        while (capacity < buffer->size + size) {
            if (capacity > SIZE_MAX / 2) return 1;
            capacity *= 2;
        }
        next = (unsigned char *)realloc(buffer->data, capacity);
        if (next == NULL) return 1;
        buffer->data = next;
        buffer->capacity = capacity;
    }
    if (size != 0) memcpy(buffer->data + buffer->size, data, size);
    buffer->size += size;
    return 0;
}

/**
 * Read a bounded serialized range.
 * @param data Serialized source.
 * @param size Total source length.
 * @param offset Mutable read position.
 * @param count Requested byte count.
 * @return Borrowed source span or NULL when out of bounds.
 */
static const unsigned char *kc_embdex_db_take(const unsigned char *data,
    size_t size, size_t *offset, size_t count)
{
    const unsigned char *span;

    if (*offset > size || count > size - *offset) return NULL;
    span = data + *offset;
    *offset += count;
    return span;
}

/**
 * Compute a portable checksum for serialized database bytes.
 * @param data Source bytes.
 * @param size Byte count.
 * @return FNV-1a checksum.
 */
static uint64_t kc_embdex_db_hash(const unsigned char *data, size_t size)
{
    uint64_t value = UINT64_C(14695981039346656037);

    for (size_t i = 0; i < size; i++) {
        value ^= data[i];
        value *= UINT64_C(1099511628211);
    }
    return value;
}

/**
 * Encode one complete record with portable float coordinates.
 * @param collection Target collection.
 * @param id Logical record identifier.
 * @param reference Reference text.
 * @param vector Collection vector.
 * @param out Receives allocated binary value.
 * @param size Receives binary value size.
 * @return KC_EMBDEX_OK or a negative status.
 */
static int kc_embdex_db_encode(const kc_embdex_collection_t *collection,
    const char *id, const char *reference, const float *vector,
    unsigned char **out, size_t *size)
{
    size_t id_size = strlen(id), text_size = strlen(reference);
    unsigned char *data;

    if (id_size > UINT32_MAX || text_size > UINT32_MAX ||
        collection->dimension > (SIZE_MAX - 8) / sizeof(float) ||
        id_size > SIZE_MAX - 8 - collection->dimension * sizeof(float) ||
        text_size > SIZE_MAX - 8 - collection->dimension * sizeof(float) -
            id_size)
        return KC_EMBDEX_EINVAL;
    *size = 8 + id_size + text_size + collection->dimension * sizeof(float);
    data = (unsigned char *)malloc(*size);
    if (data == NULL) return KC_EMBDEX_ENOMEM;
    kc_embdex_db_write32(data, (uint32_t)id_size);
    kc_embdex_db_write32(data + 4, (uint32_t)text_size);
    memcpy(data + 8, id, id_size);
    memcpy(data + 8 + id_size, reference, text_size);
    for (size_t i = 0; i < collection->dimension; i++) {
        uint32_t bits;

        memcpy(&bits, vector + i, sizeof(bits));
        kc_embdex_db_write32(data + 8 + id_size + text_size + i * 4, bits);
    }
    *out = data;
    return KC_EMBDEX_OK;
}

/**
 * Read and validate the header of one stored reference.
 * @param collection Source collection.
 * @param data Stored binary value.
 * @param size Binary value length.
 * @param id_length Receives logical ID byte length.
 * @param text_length Receives reference byte length.
 * @return Nonzero when the record representation is valid.
 */
static int kc_embdex_db_record(const kc_embdex_collection_t *collection,
    const void *data, size_t size, size_t *id_length, size_t *text_length)
{
    const unsigned char *bytes = data;

    if (size < 8 || data == NULL ||
        collection->dimension > (SIZE_MAX - 8) / 4) return 0;
    *id_length = kc_embdex_db_read32(bytes);
    *text_length = kc_embdex_db_read32(bytes + 4);
    return *id_length != 0 && *text_length != 0 &&
        *id_length <= size - 8 &&
        *text_length <= size - 8 - *id_length &&
        size - 8 - *id_length - *text_length == collection->dimension * 4;
}

/**
 * Match a serialized record against a logical identifier and reference.
 * @param collection Owning collection.
 * @param data Stored binary record.
 * @param size Record size.
 * @param id Requested logical ID.
 * @param reference Optional exact reference.
 * @return Nonzero when fields match.
 */
static int kc_embdex_db_matches(const kc_embdex_collection_t *collection,
    const void *data, size_t size, const char *id, const char *reference)
{
    size_t a, b;
    const unsigned char *bytes = data;

    if (!kc_embdex_db_record(collection, data, size, &a, &b) ||
        strlen(id) != a || memcmp(bytes + 8, id, a) != 0)
        return 0;
    return reference == NULL ||
        (strlen(reference) == b &&
        memcmp(bytes + 8 + a, reference, b) == 0);
}

/**
 * Decode a stored reference and deliver it to a callback.
 * @param collection Owning collection.
 * @param data Stored record.
 * @param size Record size.
 * @param score Match score.
 * @param callback Consumer callback.
 * @param userdata Consumer state.
 * @return KC_EMBDEX_OK, KC_EMBDEX_EFORMAT, or callback stop marker.
 */
static int kc_embdex_db_deliver(const kc_embdex_collection_t *collection,
    const void *data, size_t size, double score,
    kc_embdex_entry_fn callback, void *userdata)
{
    size_t id_size, text_size;
    const unsigned char *bytes = data;
    kc_embdex_entry_t entry;
    char *id, *reference;
    float *vector;
    int stop;

    if (!kc_embdex_db_record(collection, data, size, &id_size, &text_size))
        return KC_EMBDEX_EFORMAT;
    id = (char *)malloc(id_size + 1);
    reference = (char *)malloc(text_size + 1);
    vector = (float *)malloc(collection->dimension * sizeof(float));
    if (id == NULL || reference == NULL || vector == NULL) {
        free(id);
        free(reference);
        free(vector);
        return KC_EMBDEX_ENOMEM;
    }
    memcpy(id, bytes + 8, id_size);
    id[id_size] = '\0';
    memcpy(reference, bytes + 8 + id_size, text_size);
    reference[text_size] = '\0';
    for (size_t i = 0; i < collection->dimension; i++) {
        uint32_t bits = kc_embdex_db_read32(
            bytes + 8 + id_size + text_size + i * 4);

        memcpy(vector + i, &bits, sizeof(bits));
    }
    entry = (kc_embdex_entry_t){id, reference, vector, collection->dimension};
    stop = callback(&entry, score, userdata) != 0;
    free(vector);
    free(reference);
    free(id);
    return stop ? 1 : KC_EMBDEX_OK;
}

/**
 * Clone the committed collection state without rebuilding ANN relationships.
 * @param collection Current committed collection.
 * @param records Receives a staged record collection.
 * @param graph Receives a staged ANN graph.
 * @return KC_EMBDEX_OK or a negative status.
 */
static int kc_embdex_db_stage(const kc_embdex_collection_t *collection,
    kc_kv_t **records, kc_hnsw_t **graph)
{
    void *kv_data = NULL, *graph_data = NULL;
    size_t kv_size = 0, graph_size = 0;
    int status;

    *records = NULL;
    *graph = NULL;
    status = kc_kv_export(collection->records, &kv_data, &kv_size);
    if (status != KC_KV_OK) return KC_EMBDEX_EINDEX;
    status = kc_kv_open(records,
        &(kc_kv_options_t){.data = kv_data, .size = kv_size});
    if (status != KC_KV_OK) return KC_EMBDEX_ENOMEM;
    status = kc_hnsw_export(collection->graph, &graph_data, &graph_size);
    if (status != KC_HNSW_OK) {
        kc_kv_close(*records);
        *records = NULL;
        return KC_EMBDEX_EINDEX;
    }
    status = kc_hnsw_open(graph,
        &(kc_hnsw_options_t){.data = graph_data, .size = graph_size});
    if (status != KC_HNSW_OK) {
        kc_kv_close(*records);
        *records = NULL;
        return KC_EMBDEX_EINDEX;
    }
    return KC_EMBDEX_OK;
}

/**
 * Publish a complete staged record and index pair.
 * @param collection Mutable target collection.
 * @param records Staged record collection.
 * @param graph Staged ANN graph.
 * @return None.
 */
static void kc_embdex_db_publish(kc_embdex_collection_t *collection,
    kc_kv_t *records, kc_hnsw_t *graph)
{
    kc_kv_t *old_records = collection->records;
    kc_hnsw_t *old_graph = collection->graph;

    collection->records = records;
    collection->graph = graph;
    kc_kv_close(old_records);
    kc_hnsw_close(old_graph);
}

/**
 * Create an independent vector collection.
 * @param db Database handle.
 * @param name Unique collection name.
 * @param model Model-space identifier.
 * @param dimension Coordinate count.
 * @param metric HNSW metric.
 * @return KC_EMBDEX_OK or a negative status.
 */
int kc_embdex_db_collection(kc_embdex_db_t *db, const char *name,
    const char *model, size_t dimension, int metric)
{
    kc_embdex_collection_t collection = {0}, *collections;
    int status;

    if (db == NULL || name == NULL || !*name ||
        dimension == 0 || kc_embdex_db_find(db, name) != NULL)
        return KC_EMBDEX_EINVAL;
    collection.name = kc_embdex_db_copy(name);
    collection.model = kc_embdex_db_copy(
        model != NULL && *model ? model : "external");
    collection.dimension = dimension;
    collection.metric = metric;
    if (collection.name == NULL || collection.model == NULL) {
        kc_embdex_db_release(&collection);
        return KC_EMBDEX_ENOMEM;
    }
    status = kc_kv_open(&collection.records, NULL);
    if (status == KC_KV_OK) {
        kc_hnsw_options_t options = {.dimension = dimension, .metric = &metric};

        status = kc_hnsw_open(&collection.graph, &options);
    }
    if (status != KC_HNSW_OK) {
        kc_embdex_db_release(&collection);
        return KC_EMBDEX_EINDEX;
    }
    if (db->count == SIZE_MAX / sizeof(*collections)) {
        kc_embdex_db_release(&collection);
        return KC_EMBDEX_ENOMEM;
    }
    collections = (kc_embdex_collection_t *)realloc(db->collections,
        (db->count + 1) * sizeof(*collections));
    if (collections == NULL) {
        kc_embdex_db_release(&collection);
        return KC_EMBDEX_ENOMEM;
    }
    db->collections = collections;
    db->collections[db->count++] = collection;
    return KC_EMBDEX_OK;
}

/**
 * Return the number of collections in this database.
 * @param db Database handle.
 * @return Collection count.
 */
size_t kc_embdex_db_collection_count(const kc_embdex_db_t *db)
{
    return db == NULL ? 0 : db->count;
}

/**
 * Return one collection name owned by the database.
 * @param db Database handle.
 * @param index Zero-based collection position.
 * @return Borrowed name or NULL when out of range.
 */
const char *kc_embdex_db_collection_name(const kc_embdex_db_t *db,
    size_t index)
{
    if (db == NULL || index >= db->count) return NULL;
    return db->collections[index].name;
}

/**
 * Return the vector dimension of a declared semantic collection.
 * @param db Database handle.
 * @param collection Collection name.
 * @return Collection dimension or zero when unavailable.
 */
size_t kc_embdex_db_dimension(const kc_embdex_db_t *db,
    const char *collection)
{
    kc_embdex_collection_t *scope;

    if (db == NULL || collection == NULL) return 0;
    scope = kc_embdex_db_find(db, collection);
    return scope == NULL ? 0 : scope->dimension;
}

/**
 * Return the distance metric of a declared semantic collection.
 * @param db Database handle.
 * @param collection Collection name.
 * @return Metric constant or zero when unavailable.
 */
int kc_embdex_db_metric(const kc_embdex_db_t *db, const char *collection)
{
    kc_embdex_collection_t *scope;

    if (db == NULL || collection == NULL) return 0;
    scope = kc_embdex_db_find(db, collection);
    return scope == NULL ? 0 : scope->metric;
}

/**
 * Apply one reference mutation to a cloned state.
 * @param collection Collection metadata.
 * @param records Staged collection.
 * @param graph Staged graph.
 * @param key Stable vector identifier.
 * @param id Logical ID.
 * @param reference Reference phrase.
 * @param vector Replacement coordinates.
 * @param existing Nonzero when replacing a reference.
 * @return KC_EMBDEX_OK or a negative status.
 */
static int kc_embdex_db_apply(const kc_embdex_collection_t *collection,
    kc_kv_t *records, kc_hnsw_t *graph, const char *key,
    const char *id, const char *reference, const float *vector,
    int existing)
{
    unsigned char *value = NULL;
    size_t size = 0;
    int status = kc_embdex_db_encode(collection, id, reference,
        vector, &value, &size);

    if (status != KC_EMBDEX_OK) return status;
    status = kc_kv_set(records, key, value, size);
    free(value);
    if (status != KC_KV_OK) return KC_EMBDEX_ENOMEM;
    status = existing ? kc_hnsw_replace(graph, key, vector) :
        kc_hnsw_add(graph, key, vector);
    return status == KC_HNSW_OK ? KC_EMBDEX_OK : KC_EMBDEX_EINDEX;
}

/**
 * Add or replace a reference atomically with its ANN entry.
 * @param db Database handle.
 * @param collection Collection name.
 * @param id Stable logical identifier.
 * @param reference Reference phrase.
 * @param vector Finite collection coordinates.
 * @return KC_EMBDEX_OK or a negative status.
 */
int kc_embdex_db_set(kc_embdex_db_t *db, const char *collection,
    const char *id, const char *reference, const float *vector)
{
    kc_embdex_collection_t *scope;
    kc_kv_t *records = NULL;
    kc_hnsw_t *graph = NULL;
    char key[32];
    int existing = 0, status;

    if (db == NULL || collection == NULL || id == NULL || !*id ||
        reference == NULL || !*reference || vector == NULL)
        return KC_EMBDEX_EINVAL;
    scope = kc_embdex_db_find(db, collection);
    if (scope == NULL) return KC_EMBDEX_EINVAL;
    for (size_t i = 0; i < scope->dimension; i++)
        if (!isfinite(vector[i])) return KC_EMBDEX_EINVAL;
    key[0] = '\0';
    for (size_t i = 0; i < kc_kv_count(scope->records); i++) {
        const char *candidate;
        const void *data;
        size_t size;

        if (kc_kv_at(scope->records, i, &candidate, &data, &size) != KC_KV_OK)
            return KC_EMBDEX_EINDEX;
        if (kc_embdex_db_is_meta(candidate) ||
            !kc_embdex_db_matches(scope, data, size, id, reference))
            continue;
        {
            const unsigned char *bytes = data;
            size_t id_size = kc_embdex_db_read32(bytes);
            size_t text_size = kc_embdex_db_read32(bytes + 4);
            int unchanged = 1;

            for (size_t j = 0; j < scope->dimension; j++) {
                uint32_t stored = kc_embdex_db_read32(
                    bytes + 8 + id_size + text_size + j * 4);
                uint32_t supplied;

                memcpy(&supplied, vector + j, sizeof(supplied));
                if (stored != supplied) {
                    unchanged = 0;
                    break;
                }
            }
            if (unchanged) return KC_EMBDEX_OK;
        }
        if (strlen(candidate) >= sizeof(key)) return KC_EMBDEX_EFORMAT;
        strcpy(key, candidate);
        existing = 1;
        break;
    }
    if (!existing) {
        if (scope->sequence == UINT64_MAX) return KC_EMBDEX_EINDEX;
        snprintf(key, sizeof(key), "%llu",
            (unsigned long long)(scope->sequence + 1));
    }
    status = kc_embdex_db_stage(scope, &records, &graph);
    if (status != KC_EMBDEX_OK) return status;
    status = kc_embdex_db_apply(scope, records, graph, key, id,
        reference, vector, existing);
    if (status == KC_EMBDEX_OK) {
        kc_embdex_db_publish(scope, records, graph);
        if (!existing) scope->sequence++;
    } else {
        kc_kv_close(records);
        kc_hnsw_close(graph);
    }
    return status;
}

/**
 * Delete every reference belonging to one logical record atomically.
 * @param db Database handle.
 * @param collection Collection name.
 * @param id Logical record ID.
 * @return KC_EMBDEX_OK or a negative status.
 */
int kc_embdex_db_del(kc_embdex_db_t *db, const char *collection,
    const char *id)
{
    kc_embdex_collection_t *scope;
    kc_kv_t *records = NULL;
    kc_hnsw_t *graph = NULL;
    size_t removed = 0;
    char *meta_key;
    int status;

    if (db == NULL || collection == NULL || id == NULL || !*id)
        return KC_EMBDEX_EINVAL;
    scope = kc_embdex_db_find(db, collection);
    if (scope == NULL) return KC_EMBDEX_EINVAL;
    meta_key = kc_embdex_db_meta_key(id);
    if (meta_key == NULL) return KC_EMBDEX_ENOMEM;
    status = kc_embdex_db_stage(scope, &records, &graph);
    if (status != KC_EMBDEX_OK) {
        free(meta_key);
        return status;
    }
    for (size_t i = 0; i < kc_kv_count(records);) {
        const char *borrowed;
        const void *data;
        size_t size;
        char key[32];

        if (kc_kv_at(records, i, &borrowed, &data, &size) != KC_KV_OK) {
            status = KC_EMBDEX_EINDEX;
            break;
        }
        if (kc_embdex_db_is_meta(borrowed) ||
            !kc_embdex_db_matches(scope, data, size, id, NULL)) {
            i++;
            continue;
        }
        if (strlen(borrowed) >= sizeof(key)) {
            status = KC_EMBDEX_EFORMAT;
            break;
        }
        strcpy(key, borrowed);
        if (kc_hnsw_remove(graph, key) != KC_HNSW_OK ||
            kc_kv_del(records, key) != KC_KV_OK) {
            status = KC_EMBDEX_EINDEX;
            break;
        }
        removed++;
    }
    if (status == KC_EMBDEX_OK) {
        int deleted = kc_kv_del(records, meta_key);

        if (deleted == KC_KV_OK) removed++;
        else if (deleted != KC_KV_NOT_FOUND) status = KC_EMBDEX_EINDEX;
    }
    free(meta_key);
    if (status == KC_EMBDEX_OK && removed != 0)
        kc_embdex_db_publish(scope, records, graph);
    else {
        kc_kv_close(records);
        kc_hnsw_close(graph);
    }
    return status;
}

/**
 * Set or remove the JSON metadata shared by one logical record.
 * The document is stored in the same key-value snapshot as vector references.
 * @param db Database handle.
 * @param collection Target collection.
 * @param id Logical record identifier.
 * @param json JSON document, or NULL to remove it.
 * @return KC_EMBDEX_OK or a negative status.
 */
int kc_embdex_db_meta_set(kc_embdex_db_t *db, const char *collection,
    const char *id, const char *json)
{
    kc_embdex_collection_t *scope;
    kc_kv_t *staged = NULL;
    void *bytes = NULL;
    size_t size = 0;
    char *key;
    int status;

    if (db == NULL || collection == NULL || id == NULL || !*id ||
        (json != NULL && !*json)) return KC_EMBDEX_EINVAL;
    if (json != NULL) {
        JSON_Value *document = json_parse_string(json);
        int valid = document != NULL &&
            json_value_get_object(document) != NULL;

        json_value_free(document);
        if (!valid) return KC_EMBDEX_EINVAL;
    }
    scope = kc_embdex_db_find(db, collection);
    if (scope == NULL) return KC_EMBDEX_EINVAL;
    key = kc_embdex_db_meta_key(id);
    if (key == NULL) return KC_EMBDEX_ENOMEM;
    status = kc_kv_export(scope->records, &bytes, &size);
    if (status == KC_KV_OK)
        status = kc_kv_open(&staged,
            &(kc_kv_options_t){.data = bytes, .size = size});
    if (status != KC_KV_OK) {
        kc_kv_close(staged);
        free(key);
        return KC_EMBDEX_ENOMEM;
    }
    status = json == NULL ? kc_kv_del(staged, key) :
        kc_kv_set(staged, key, json, strlen(json) + 1);
    free(key);
    if (status == KC_KV_OK) {
        kc_kv_t *previous = scope->records;

        scope->records = staged;
        kc_kv_close(previous);
        return KC_EMBDEX_OK;
    }
    kc_kv_close(staged);
    return status == KC_KV_NOT_FOUND ? KC_EMBDEX_OK : KC_EMBDEX_ENOMEM;
}

/**
 * Return borrowed JSON metadata for a logical ID.
 * The value remains valid until that collection changes or closes.
 * @param db Database handle.
 * @param collection Target collection.
 * @param id Logical record identifier.
 * @param out Receives JSON text or NULL if absent.
 * @return KC_EMBDEX_OK or a negative status.
 */
int kc_embdex_db_meta_get(const kc_embdex_db_t *db,
    const char *collection, const char *id, const char **out)
{
    kc_embdex_collection_t *scope;
    const void *bytes = NULL;
    size_t size = 0;
    char *key;
    int status;

    if (out != NULL) *out = NULL;
    if (db == NULL || collection == NULL || id == NULL || !*id ||
        out == NULL) return KC_EMBDEX_EINVAL;
    scope = kc_embdex_db_find(db, collection);
    if (scope == NULL) return KC_EMBDEX_EINVAL;
    key = kc_embdex_db_meta_key(id);
    if (key == NULL) return KC_EMBDEX_ENOMEM;
    status = kc_kv_get(scope->records, key, &bytes, &size);
    free(key);
    if (status == KC_KV_NOT_FOUND) return KC_EMBDEX_OK;
    if (status != KC_KV_OK) return KC_EMBDEX_EINDEX;
    if (size == 0 || bytes == NULL ||
        ((const unsigned char *)bytes)[size - 1] != 0)
        return KC_EMBDEX_EFORMAT;
    *out = (const char *)bytes;
    return KC_EMBDEX_OK;
}

typedef struct {
    char *id;
    size_t references;
    int match;
} kc_embdex_record_slot_t;

/**
 * Compare record IDs for stable lexical pagination.
 * @param first First record slot.
 * @param second Second record slot.
 * @return Lexical identifier ordering.
 */
static int kc_embdex_db_order(const void *first, const void *second)
{
    const kc_embdex_record_slot_t *a = first, *b = second;

    return strcmp(a->id, b->id);
}

/**
 * Compare selected metadata fields using JSON value equality.
 * All supplied fields must exist and match; unrelated fields are ignored.
 * @param metadata Stored JSON metadata, or NULL.
 * @param filter Parsed JSON object with required field values.
 * @return Nonzero when the record matches.
 */
static int kc_embdex_db_match(const char *metadata, const JSON_Object *filter)
{
    JSON_Value *document;
    JSON_Object *object;
    int matched = 1;

    if (filter == NULL || json_object_get_count(filter) == 0) return 1;
    if (metadata == NULL) return 0;
    document = json_parse_string(metadata);
    if (document == NULL) return 0;
    object = json_value_get_object(document);
    if (object == NULL) matched = 0;
    else for (size_t i = 0; i < json_object_get_count(filter); i++) {
        const char *name = json_object_get_name(filter, i);
        JSON_Value *value = json_object_get_value(object, name);

        if (value == NULL || !json_value_equals(value,
            json_object_get_value_at(filter, i))) {
            matched = 0;
            break;
        }
    }
    json_value_free(document);
    return matched;
}

/**
 * Decode and validate metadata equality filter conditions.
 * @param json Optional JSON object string.
 * @return Owned JSON value, or NULL for absence or invalid input.
 */
static JSON_Value *kc_embdex_db_filter(const char *json)
{
    JSON_Value *value;

    if (json == NULL) return NULL;
    value = json_parse_string(json);
    if (value != NULL && json_value_get_object(value) != NULL) return value;
    json_value_free(value);
    return NULL;
}

/**
 * List distinct logical Records in stable ID order, after filtering.
 * @param db Database handle.
 * @param collection Collection name.
 * @param filter Optional JSON metadata equality conditions.
 * @param offset Number of matching Records to skip.
 * @param limit Maximum Records to visit.
 * @param callback Receives paged Record summaries.
 * @param userdata Callback context.
 * @param total Receives the total matching Record count.
 * @return KC_EMBDEX_OK or a negative status.
 */
int kc_embdex_db_records(const kc_embdex_db_t *db, const char *collection,
    const char *filter, size_t offset, size_t limit,
    kc_embdex_record_fn callback, void *userdata, size_t *total)
{
    kc_embdex_collection_t *scope;
    kc_embdex_record_slot_t *slots = NULL;
    JSON_Value *conditions = NULL;
    const JSON_Object *criteria;
    size_t count, emitted = 0, skipped = 0;
    int status = KC_EMBDEX_OK;

    if (total != NULL) *total = 0;
    if (db == NULL || collection == NULL || callback == NULL || total == NULL)
        return KC_EMBDEX_EINVAL;
    scope = kc_embdex_db_find(db, collection);
    if (scope == NULL) return KC_EMBDEX_EINVAL;
    conditions = kc_embdex_db_filter(filter);
    if (filter != NULL && conditions == NULL) return KC_EMBDEX_EINVAL;
    criteria = conditions == NULL ? NULL : json_value_get_object(conditions);
    count = kc_kv_count(scope->records);
    if (count > SIZE_MAX / sizeof(*slots)) {
        status = KC_EMBDEX_ENOMEM;
        goto done;
    }
    slots = (kc_embdex_record_slot_t *)calloc(count ? count : 1,
        sizeof(*slots));
    if (slots == NULL) {
        status = KC_EMBDEX_ENOMEM;
        goto done;
    }
    for (size_t i = 0; i < count; i++) {
        const char *key, *id;
        const void *data;
        size_t size, id_length, text_length;
        int metadata_key;

        if (kc_kv_at(scope->records, i, &key, &data, &size) != KC_KV_OK) {
            status = KC_EMBDEX_EINDEX;
            goto done;
        }
        metadata_key = kc_embdex_db_is_meta(key);
        if (metadata_key) {
            id = key + 2;
            id_length = strlen(id);
        } else {
            if (!kc_embdex_db_record(scope, data, size,
                &id_length, &text_length)) {
                status = KC_EMBDEX_EFORMAT;
                goto done;
            }
            id = (const char *)data + 8;
        }
        if (id_length == 0 || id_length == SIZE_MAX) {
            status = KC_EMBDEX_EFORMAT;
            goto done;
        }
        slots[i].id = (char *)malloc(id_length + 1);
        if (slots[i].id == NULL) {
            status = KC_EMBDEX_ENOMEM;
            goto done;
        }
        memcpy(slots[i].id, id, id_length);
        slots[i].id[id_length] = '\0';
        slots[i].references = !metadata_key;
    }
    qsort(slots, count, sizeof(*slots), kc_embdex_db_order);
    for (size_t i = 0; i < count;) {
        const char *metadata = NULL;
        size_t next = i + 1;

        while (next < count && strcmp(slots[i].id, slots[next].id) == 0) {
            slots[i].references += slots[next].references;
            next++;
        }
        status = kc_embdex_db_meta_get(db, collection, slots[i].id,
            &metadata);
        if (status != KC_EMBDEX_OK) goto done;
        if (kc_embdex_db_match(metadata, criteria)) {
            slots[i].match = 1;
            (*total)++;
        }
        i = next;
    }
    for (size_t i = 0; i < count && emitted < limit;) {
        const char *metadata = NULL;
        size_t next = i + 1;

        while (next < count && strcmp(slots[i].id, slots[next].id) == 0)
            next++;
        if (slots[i].match && skipped++ >= offset) {
            kc_embdex_record_t record;

            status = kc_embdex_db_meta_get(db, collection, slots[i].id,
                &metadata);
            if (status != KC_EMBDEX_OK) goto done;
            record = (kc_embdex_record_t){slots[i].id, metadata,
                slots[i].references};
            emitted++;
            if (callback(&record, userdata) != 0) break;
        }
        i = next;
    }
done:
    for (size_t i = 0; slots != NULL && i < count; i++)
        free(slots[i].id);
    free(slots);
    json_value_free(conditions);
    return status;
}

/**
 * Enumerate references belonging to one record.
 * @param db Database handle.
 * @param collection Collection name.
 * @param id Record identifier.
 * @param callback Reference visitor.
 * @param userdata Visitor state.
 * @return KC_EMBDEX_OK or a negative status.
 */
int kc_embdex_db_get(const kc_embdex_db_t *db, const char *collection,
    const char *id, kc_embdex_entry_fn callback, void *userdata)
{
    kc_embdex_collection_t *scope;

    if (db == NULL || collection == NULL || id == NULL || !*id ||
        callback == NULL) return KC_EMBDEX_EINVAL;
    scope = kc_embdex_db_find(db, collection);
    if (scope == NULL) return KC_EMBDEX_EINVAL;
    for (size_t i = 0; i < kc_kv_count(scope->records); i++) {
        const char *key;
        const void *data;
        size_t size;
        int status;

        if (kc_kv_at(scope->records, i, &key, &data, &size) != KC_KV_OK)
            return KC_EMBDEX_EINDEX;
        if (kc_embdex_db_is_meta(key) ||
            !kc_embdex_db_matches(scope, data, size, id, NULL)) continue;
        status = kc_embdex_db_deliver(scope, data, size, 0,
            callback, userdata);
        if (status < 0) return status;
        if (status > 0) break;
    }
    return KC_EMBDEX_OK;
}

/**
 * Match metadata for the logical ID stored in one reference.
 * @param db Database handle.
 * @param collection Collection name.
 * @param scope Owning collection.
 * @param data Stored reference bytes.
 * @param size Exact reference length.
 * @param criteria Optional metadata equality filter.
 * @param match Receives whether the reference belongs to a matched Record.
 * @return KC_EMBDEX_OK or a negative status.
 */
static int kc_embdex_db_match_reference(const kc_embdex_db_t *db,
    const char *collection, const kc_embdex_collection_t *scope,
    const void *data, size_t size, const JSON_Object *criteria, int *match)
{
    size_t id_length, text_length;
    const char *metadata = NULL;
    char *id;
    int status;

    *match = 1;
    if (criteria == NULL || json_object_get_count(criteria) == 0)
        return KC_EMBDEX_OK;
    if (!kc_embdex_db_record(scope, data, size, &id_length, &text_length))
        return KC_EMBDEX_EFORMAT;
    id = (char *)malloc(id_length + 1);
    if (id == NULL) return KC_EMBDEX_ENOMEM;
    memcpy(id, (const unsigned char *)data + 8, id_length);
    id[id_length] = '\0';
    status = kc_embdex_db_meta_get(db, collection, id, &metadata);
    if (status == KC_EMBDEX_OK)
        *match = kc_embdex_db_match(metadata, criteria);
    free(id);
    return status;
}

/**
 * Search a Collection with optional exact JSON metadata conditions.
 * Search expands the ANN candidate count when filtering excludes neighbors.
 * @param db Database handle.
 * @param collection Collection name.
 * @param vector Query coordinates.
 * @param limit Maximum returned references.
 * @param threshold Metric-specific acceptance score.
 * @param filter Optional JSON metadata equality conditions.
 * @param callback Ranked reference visitor.
 * @param userdata Visitor state.
 * @return KC_EMBDEX_OK or a negative status.
 */
int kc_embdex_db_search(const kc_embdex_db_t *db, const char *collection,
    const float *vector, size_t limit, double threshold, const char *filter,
    kc_embdex_entry_fn callback, void *userdata)
{
    kc_embdex_collection_t *scope;
    kc_hnsw_result_t *results = NULL;
    JSON_Value *conditions = NULL;
    const JSON_Object *criteria;
    size_t count = 0, depth = limit, accepted = 0;
    int status = KC_EMBDEX_OK;

    if (db == NULL || collection == NULL || vector == NULL ||
        callback == NULL || isnan(threshold)) return KC_EMBDEX_EINVAL;
    scope = kc_embdex_db_find(db, collection);
    if (scope == NULL) return KC_EMBDEX_EINVAL;
    for (size_t i = 0; i < scope->dimension; i++)
        if (!isfinite(vector[i])) return KC_EMBDEX_EINVAL;
    conditions = kc_embdex_db_filter(filter);
    if (filter != NULL && conditions == NULL) return KC_EMBDEX_EINVAL;
    criteria = conditions == NULL ? NULL : json_value_get_object(conditions);
    if (limit == 0) goto done;
    for (;;) {
        size_t matches = 0;

        status = kc_hnsw_search(scope->graph, vector, depth, threshold,
            &results, &count);
        if (status != KC_HNSW_OK) {
            status = KC_EMBDEX_EINDEX;
            goto done;
        }
        if (criteria == NULL || json_object_get_count(criteria) == 0) break;
        for (size_t i = 0; i < count; i++) {
            const void *data;
            size_t size;
            int match;

            if (kc_kv_get(scope->records, results[i].id,
                &data, &size) != KC_KV_OK) {
                status = KC_EMBDEX_EINDEX;
                goto done;
            }
            status = kc_embdex_db_match_reference(db, collection, scope,
                data, size, criteria, &match);
            if (status != KC_EMBDEX_OK) goto done;
            if (match && ++matches >= limit) break;
        }
        if (matches >= limit || count < depth || depth > SIZE_MAX / 2)
            break;
        depth *= 2;
    }
    for (size_t i = 0; i < count && accepted < limit; i++) {
        const void *data;
        size_t size;
        int match;

        if (kc_kv_get(scope->records, results[i].id,
            &data, &size) != KC_KV_OK) {
            status = KC_EMBDEX_EINDEX;
            goto done;
        }
        status = kc_embdex_db_match_reference(db, collection, scope,
            data, size, criteria, &match);
        if (status != KC_EMBDEX_OK) goto done;
        if (!match) continue;
        status = kc_embdex_db_deliver(scope, data, size, results[i].score,
            callback, userdata);
        if (status < 0) goto done;
        accepted++;
        if (status > 0) {
            status = KC_EMBDEX_OK;
            break;
        }
    }
done:
    json_value_free(conditions);
    return status;
}

/**
 * Export one complete validated database binary value.
 * @param db Database handle.
 * @param data Receives borrowed serialized bytes.
 * @param size Receives byte length.
 * @return KC_EMBDEX_OK or a negative status.
 */
int kc_embdex_db_export(kc_embdex_db_t *db,
    const void **data, size_t *size)
{
    kc_embdex_buffer_t buffer = {0};
    unsigned char header[40];
    int status = KC_EMBDEX_ENOMEM;

    if (data != NULL) *data = NULL;
    if (size != NULL) *size = 0;
    if (db == NULL || data == NULL || size == NULL ||
        db->count > UINT32_MAX) return KC_EMBDEX_EINVAL;
    memcpy(header, kc_embdex_db_magic, 8);
    kc_embdex_db_write32(header + 8, 1);
    kc_embdex_db_write32(header + 12, (uint32_t)db->count);
    if (kc_embdex_db_append(&buffer, header, 16)) goto failed;
    for (size_t i = 0; i < db->count; i++) {
        kc_embdex_collection_t *collection = &db->collections[i];
        void *kv_bytes = NULL, *graph_bytes = NULL;
        size_t kv_size = 0, graph_size = 0;
        size_t name_size = strlen(collection->name);
        size_t model_size = strlen(collection->model);

        if (name_size > UINT32_MAX || model_size > UINT32_MAX ||
            kc_kv_export(collection->records, &kv_bytes, &kv_size) != KC_KV_OK ||
            kc_hnsw_export(collection->graph, &graph_bytes,
                &graph_size) != KC_HNSW_OK)
            goto failed;
        kc_embdex_db_write32(header, (uint32_t)name_size);
        kc_embdex_db_write32(header + 4, (uint32_t)model_size);
        kc_embdex_db_write64(header + 8, collection->dimension);
        kc_embdex_db_write32(header + 16, (uint32_t)collection->metric);
        kc_embdex_db_write64(header + 20, collection->sequence);
        kc_embdex_db_write64(header + 28, kv_size);
        kc_embdex_db_write32(header + 36, (uint32_t)graph_size);
        if (graph_size > UINT32_MAX ||
            kc_embdex_db_append(&buffer, header, 40) ||
            kc_embdex_db_append(&buffer, collection->name, name_size) ||
            kc_embdex_db_append(&buffer, collection->model, model_size) ||
            kc_embdex_db_append(&buffer, kv_bytes, kv_size) ||
            kc_embdex_db_append(&buffer, graph_bytes, graph_size))
            goto failed;
    }
    kc_embdex_db_write64(header,
        kc_embdex_db_hash(buffer.data, buffer.size));
    if (kc_embdex_db_append(&buffer, header, 8)) goto failed;
    free(db->snapshot);
    db->snapshot = buffer.data;
    *data = buffer.data;
    *size = buffer.size;
    status = KC_EMBDEX_OK;
failed:
    if (status != KC_EMBDEX_OK) free(buffer.data);
    return status;
}

/**
 * Restore one collection including its original graph topology.
 * @param db Database under construction.
 * @param data Serialized database data.
 * @param size Total available bytes without the checksum.
 * @param offset Mutable read position.
 * @return KC_EMBDEX_OK or a negative status.
 */
static int kc_embdex_db_restore(kc_embdex_db_t *db,
    const unsigned char *data, size_t size, size_t *offset)
{
    const unsigned char *header = kc_embdex_db_take(data, size, offset, 40);
    const unsigned char *name_data, *model_data, *kv_data, *graph_data;
    size_t name_size, model_size, dimension, kv_size, graph_size;
    kc_embdex_collection_t *collection;
    kc_kv_t *records = NULL;
    kc_hnsw_t *graph = NULL;
    char *name, *model;
    uint64_t sequence;
    int metric, status;

    if (header == NULL) return KC_EMBDEX_EFORMAT;
    name_size = kc_embdex_db_read32(header);
    model_size = kc_embdex_db_read32(header + 4);
    if (kc_embdex_db_read64(header + 8) > SIZE_MAX ||
        kc_embdex_db_read64(header + 28) > SIZE_MAX)
        return KC_EMBDEX_EFORMAT;
    dimension = (size_t)kc_embdex_db_read64(header + 8);
    metric = (int)kc_embdex_db_read32(header + 16);
    sequence = kc_embdex_db_read64(header + 20);
    kv_size = (size_t)kc_embdex_db_read64(header + 28);
    graph_size = kc_embdex_db_read32(header + 36);
    name_data = kc_embdex_db_take(data, size, offset, name_size);
    model_data = kc_embdex_db_take(data, size, offset, model_size);
    kv_data = kc_embdex_db_take(data, size, offset, kv_size);
    graph_data = kc_embdex_db_take(data, size, offset, graph_size);
    if (name_data == NULL || model_data == NULL || kv_data == NULL ||
        graph_data == NULL || name_size == 0 || model_size == 0 ||
        memchr(name_data, 0, name_size) != NULL ||
        memchr(model_data, 0, model_size) != NULL)
        return KC_EMBDEX_EFORMAT;
    name = (char *)malloc(name_size + 1);
    model = (char *)malloc(model_size + 1);
    if (name == NULL || model == NULL) {
        free(name);
        free(model);
        return KC_EMBDEX_ENOMEM;
    }
    memcpy(name, name_data, name_size);
    name[name_size] = '\0';
    memcpy(model, model_data, model_size);
    model[model_size] = '\0';
    status = kc_embdex_db_collection(db, name, model, dimension, metric);
    free(name);
    free(model);
    if (status != KC_EMBDEX_OK) return KC_EMBDEX_EFORMAT;
    collection = &db->collections[db->count - 1];
    if (kc_kv_open(&records,
        &(kc_kv_options_t){.data = kv_data, .size = kv_size}) != KC_KV_OK ||
        kc_hnsw_open(&graph,
        &(kc_hnsw_options_t){.data = graph_data,
            .size = graph_size}) != KC_HNSW_OK ||
        kc_hnsw_dimension(graph) != dimension ||
        kc_hnsw_metric(graph) != metric) {
        kc_kv_close(records);
        kc_hnsw_close(graph);
        return KC_EMBDEX_EFORMAT;
    }
    {
        size_t references = 0, count = kc_kv_count(records);

        for (size_t i = 0; i < count; i++) {
            const char *key;
            const void *value;
            size_t length;

            if (kc_kv_at(records, i, &key, &value, &length) != KC_KV_OK)
                break;
            if (kc_embdex_db_is_meta(key)) {
                if (length == 0 || value == NULL ||
                    ((const unsigned char *)value)[length - 1] != 0)
                    break;
            } else references++;
            if (i + 1 == count && references == kc_hnsw_count(graph)) {
                kc_embdex_db_publish(collection, records, graph);
                collection->sequence = sequence;
                return KC_EMBDEX_OK;
            }
        }
        if (count == 0 && kc_hnsw_count(graph) == 0) {
            kc_embdex_db_publish(collection, records, graph);
            collection->sequence = sequence;
            return KC_EMBDEX_OK;
        }
    }
    kc_kv_close(records);
    kc_hnsw_close(graph);
    return KC_EMBDEX_EFORMAT;
}

/**
 * Create a database or restore a complete portable binary state.
 * @param out Receives new database handle.
 * @param data Optional serialized database.
 * @param size Exact byte count.
 * @return KC_EMBDEX_OK or a negative status.
 */
int kc_embdex_db_open(kc_embdex_db_t **out, const void *data, size_t size)
{
    const unsigned char *bytes = data;
    kc_embdex_db_t *db;
    size_t offset = 16;
    uint32_t count;
    int status = KC_EMBDEX_OK;

    if (out == NULL) return KC_EMBDEX_EINVAL;
    *out = NULL;
    if ((data == NULL && size != 0) ||
        (data != NULL && size == 0)) return KC_EMBDEX_EINVAL;
    db = (kc_embdex_db_t *)calloc(1, sizeof(*db));
    if (db == NULL) return KC_EMBDEX_ENOMEM;
    if (data != NULL) {
        if (size < 24 || memcmp(bytes, kc_embdex_db_magic, 8) != 0 ||
            kc_embdex_db_read32(bytes + 8) != 1 ||
            kc_embdex_db_read64(bytes + size - 8) !=
                kc_embdex_db_hash(bytes, size - 8)) {
            status = KC_EMBDEX_EFORMAT;
            goto failed;
        }
        count = kc_embdex_db_read32(bytes + 12);
        for (uint32_t i = 0; i < count; i++) {
            status = kc_embdex_db_restore(db, bytes, size - 8, &offset);
            if (status != KC_EMBDEX_OK) goto failed;
        }
        if (offset != size - 8) {
            status = KC_EMBDEX_EFORMAT;
            goto failed;
        }
    }
    *out = db;
    return KC_EMBDEX_OK;
failed:
    kc_embdex_db_close(db);
    return status;
}

/**
 * Close the database and all of its owned collection state.
 * @param db Database handle, or NULL.
 * @return None.
 */
void kc_embdex_db_close(kc_embdex_db_t *db)
{
    if (db == NULL) return;
    for (size_t i = 0; i < db->count; i++)
        kc_embdex_db_release(&db->collections[i]);
    free(db->collections);
    free(db->snapshot);
    free(db->file_path);
    free(db);
}

#define KC_EMBDEX_FILE_HEADER 32U
#define KC_EMBDEX_FRAME_HEADER 40U
#define KC_EMBDEX_FRAME_FOOTER 24U
#define KC_EMBDEX_PAGE_SIZE 4096U

static const unsigned char kc_embdex_file_magic[8] = {
    'E', 'M', 'B', 'D', 'X', 'F', '0', '1'
};
static const unsigned char kc_embdex_frame_magic[8] = {
    'E', 'M', 'B', 'D', 'X', 'D', '0', '1'
};
static const unsigned char kc_embdex_commit_magic[8] = {
    'E', 'M', 'B', 'C', 'O', 'M', 'I', 'T'
};

/**
 * Decode one unsigned 32-bit number in portable byte order.
 * @param data Four source bytes.
 * @return Decoded number.
 */
static uint32_t kc_embdex_file_read32(const unsigned char *data)
{
    return (uint32_t)data[0] | ((uint32_t)data[1] << 8) |
        ((uint32_t)data[2] << 16) | ((uint32_t)data[3] << 24);
}

/**
 * Decode one unsigned 64-bit number in portable byte order.
 * @param data Eight source bytes.
 * @return Decoded number.
 */
static uint64_t kc_embdex_file_read64(const unsigned char *data)
{
    uint64_t value = 0;

    for (size_t i = 0; i < 8; i++)
        value |= (uint64_t)data[i] << (8 * i);
    return value;
}

/**
 * Encode one unsigned 32-bit number in portable byte order.
 * @param data Four destination bytes.
 * @param value Number to encode.
 * @return None.
 */
static void kc_embdex_file_write32(unsigned char *data, uint32_t value)
{
    for (size_t i = 0; i < 4; i++)
        data[i] = (unsigned char)(value >> (8 * i));
}

/**
 * Encode one unsigned 64-bit number in portable byte order.
 * @param data Eight destination bytes.
 * @param value Number to encode.
 * @return None.
 */
static void kc_embdex_file_write64(unsigned char *data, uint64_t value)
{
    for (size_t i = 0; i < 8; i++)
        data[i] = (unsigned char)(value >> (8 * i));
}

/**
 * Compute an integrity checksum over serialized bytes.
 * @param data Byte sequence.
 * @param size Byte count.
 * @return FNV-1a checksum.
 */
static uint64_t kc_embdex_file_hash(const unsigned char *data, size_t size)
{
    uint64_t hash = UINT64_C(14695981039346656037);

    for (size_t i = 0; i < size; i++) {
        hash ^= data[i];
        hash *= UINT64_C(1099511628211);
    }
    return hash;
}

/**
 * Flush userspace and operating-system buffers to durable storage.
 * @param file Open file for writing.
 * @return Zero on success, nonzero on failure.
 */
static int kc_embdex_file_sync(FILE *file)
{
    if (fflush(file) != 0) return 1;
#ifdef _WIN32
    return _commit(_fileno(file)) != 0;
#else
    return fsync(fileno(file)) != 0;
#endif
}

/**
 * Resize a writable file to a known committed boundary.
 * @param file Open writable file.
 * @param size Exact byte offset to retain.
 * @return Zero on success, nonzero on failure.
 */
static int kc_embdex_file_truncate(FILE *file, long size)
{
#ifdef _WIN32
    return _chsize_s(_fileno(file), (size_t)size) != 0;
#else
    return ftruncate(fileno(file), size) != 0;
#endif
}

typedef struct {
#ifdef _WIN32
    HANDLE handle;
#else
    int fd;
#endif
} kc_embdex_file_lock_t;

/**
 * Open an existing ordinary file without following symbolic links.
 * @param path Native filename.
 * @param writable Nonzero for read and write access.
 * @return Owned stream, or NULL with errno set.
 */
static FILE *kc_embdex_file_open(const char *path, int writable)
{
    FILE *file;
#ifdef _WIN32
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE handle = CreateFileA(path, GENERIC_READ |
        (writable ? GENERIC_WRITE : 0), FILE_SHARE_READ |
        FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    int fd;

    if (handle == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();

        errno = error == ERROR_FILE_NOT_FOUND ||
            error == ERROR_PATH_NOT_FOUND ? ENOENT : EIO;
        return NULL;
    }
    if (GetFileType(handle) != FILE_TYPE_DISK ||
        !GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY |
            FILE_ATTRIBUTE_REPARSE_POINT)) || info.nNumberOfLinks != 1) {
        CloseHandle(handle);
        errno = EIO;
        return NULL;
    }
    fd = _open_osfhandle((intptr_t)handle,
        _O_BINARY | (writable ? _O_RDWR : _O_RDONLY));
    if (fd < 0) {
        CloseHandle(handle);
        return NULL;
    }
    file = _fdopen(fd, writable ? "rb+" : "rb");
    if (file == NULL) _close(fd);
#else
    struct stat info;
    int flags = writable ? O_RDWR : O_RDONLY;
    int fd;

#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
#ifdef O_NONBLOCK
    flags |= O_NONBLOCK;
#endif
    fd = open(path, flags);
    if (fd < 0) return NULL;
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) ||
        info.st_nlink != 1) {
        close(fd);
        errno = EIO;
        return NULL;
    }
    file = fdopen(fd, writable ? "rb+" : "rb");
    if (file == NULL) close(fd);
#endif
    return file;
}

/**
 * Serialize native commits across independently opened handles.
 * @param path Database filename.
 * @param lock Receives the owned operation lock on success.
 * @return Embdex status.
 */
static int kc_embdex_file_lock(const char *path, kc_embdex_file_lock_t *lock)
{
#ifdef __EMSCRIPTEN__
    (void)path;
    lock->fd = -1;
    return KC_EMBDEX_OK;
#else
    const char suffix[] = ".embdex.lock";
    size_t length = strlen(path);
    char *name;
    int status = KC_EMBDEX_EIO;

    if (length > SIZE_MAX - sizeof(suffix)) return KC_EMBDEX_EINVAL;
    name = malloc(length + sizeof(suffix));
    if (name == NULL) return KC_EMBDEX_ENOMEM;
    memcpy(name, path, length);
    memcpy(name + length, suffix, sizeof(suffix));
#ifdef _WIN32
    OVERLAPPED offset = {0};
    BY_HANDLE_FILE_INFORMATION info;

    lock->handle = CreateFileA(name, GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
        FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (lock->handle != INVALID_HANDLE_VALUE) {
        if (GetFileType(lock->handle) == FILE_TYPE_DISK &&
            GetFileInformationByHandle(lock->handle, &info) &&
            !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY |
                FILE_ATTRIBUTE_REPARSE_POINT)) && info.nNumberOfLinks == 1 &&
            LockFileEx(lock->handle, LOCKFILE_EXCLUSIVE_LOCK,
                0, 1, 0, &offset))
            status = KC_EMBDEX_OK;
        else CloseHandle(lock->handle);
    }
#else
    struct stat info;
    int flags = O_RDWR | O_CREAT;
    int result;

#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
#ifdef O_NONBLOCK
    flags |= O_NONBLOCK;
#endif
    lock->fd = open(name, flags, 0600);
    if (lock->fd >= 0) {
        if (fstat(lock->fd, &info) == 0 && S_ISREG(info.st_mode) &&
            info.st_nlink == 1 &&
            fcntl(lock->fd, F_SETFD, FD_CLOEXEC) == 0) {
            do {
                result = flock(lock->fd, LOCK_EX);
            } while (result < 0 && errno == EINTR);
            if (result == 0) status = KC_EMBDEX_OK;
        }
        if (status != KC_EMBDEX_OK) close(lock->fd);
    }
#endif
    free(name);
    return status;
#endif
}

/**
 * Release a commit lock without unlinking its stable lock file.
 * @param lock Owned operation lock.
 * @return void
 */
static void kc_embdex_file_unlock(kc_embdex_file_lock_t *lock)
{
#ifdef __EMSCRIPTEN__
    (void)lock;
#elif defined(_WIN32)
    OVERLAPPED offset = {0};

    UnlockFileEx(lock->handle, 0, 1, 0, &offset);
    CloseHandle(lock->handle);
#else
    close(lock->fd);
#endif
}

/**
 * Create an exclusive temporary file adjacent to the database.
 * @param path Database filename.
 * @param out Receives the owned temporary filename on success.
 * @return Owned binary stream or NULL.
 */
static FILE *kc_embdex_file_temp(const char *path, char **out)
{
    size_t length = strlen(path);
    char *name;
    FILE *file = NULL;
    int fd;

    *out = NULL;
    if (length > SIZE_MAX - 64) return NULL;
    name = malloc(length + 64);
    if (name == NULL) return NULL;
#ifdef _WIN32
    for (unsigned i = 0; i < 128; i++) {
        HANDLE handle;

        snprintf(name, length + 64, "%s.tmp.%lu.%lu.%u", path,
            (unsigned long)GetCurrentProcessId(),
            (unsigned long)GetTickCount(), i);
        handle = CreateFileA(name, GENERIC_WRITE, 0, NULL, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL, NULL);
        if (handle == INVALID_HANDLE_VALUE) {
            DWORD error = GetLastError();

            if (error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS)
                continue;
            break;
        }
        fd = _open_osfhandle((intptr_t)handle, _O_BINARY | _O_WRONLY);
        if (fd < 0) CloseHandle(handle);
        else {
            file = _fdopen(fd, "wb");
            if (file == NULL) _close(fd);
        }
        if (file == NULL) DeleteFileA(name);
        break;
    }
#else
    snprintf(name, length + 64, "%s.tmp.XXXXXX", path);
    fd = mkstemp(name);
    if (fd >= 0) {
        file = fdopen(fd, "wb");
        if (file == NULL) {
            close(fd);
            remove(name);
        }
    }
#endif
    if (file == NULL) free(name);
    else *out = name;
    return file;
}

/**
 * Synchronize the parent directory after renaming a native snapshot.
 * @param path Database filename.
 * @return Zero on success or nonzero on failure.
 */
static int kc_embdex_file_sync_parent(const char *path)
{
#if defined(_WIN32) || defined(__EMSCRIPTEN__)
    (void)path;
    return 0;
#else
    char *directory = kc_embdex_db_copy(path);
    char *slash;
    int fd, status;

    if (directory == NULL) return 1;
    slash = strrchr(directory, '/');
    if (slash == NULL) {
        free(directory);
        directory = kc_embdex_db_copy(".");
        if (directory == NULL) return 1;
    } else if (slash == directory) slash[1] = 0;
    else *slash = 0;
    fd = open(directory, O_RDONLY | O_DIRECTORY);
    free(directory);
    if (fd < 0) return 1;
    status = fsync(fd) != 0;
    if (close(fd) != 0) status = 1;
    return status;
#endif
}

/**
 * Replace one file with a fully written exclusive temporary snapshot.
 * @param path Destination filename.
 * @param data Serialized database snapshot.
 * @param size Exact snapshot length.
 * @return KC_EMBDEX_OK or a negative status.
 */
static int kc_embdex_file_base(const char *path,
    const unsigned char *data, size_t size)
{
    unsigned char header[KC_EMBDEX_FILE_HEADER] = {0};
    char *temporary = NULL;
    FILE *file = kc_embdex_file_temp(path, &temporary);
    int status = KC_EMBDEX_EIO;

    if (file == NULL) return status;
    memcpy(header, kc_embdex_file_magic, 8);
    kc_embdex_file_write32(header + 8, 1);
    kc_embdex_file_write64(header + 16, (uint64_t)size);
    kc_embdex_file_write64(header + 24,
        kc_embdex_file_hash(data, size));
    if (fwrite(header, 1, sizeof(header), file) != sizeof(header) ||
        fwrite(data, 1, size, file) != size ||
        kc_embdex_file_sync(file) != 0) goto failed;
    if (fclose(file) != 0) {
        file = NULL;
        goto failed;
    }
    file = NULL;
#ifdef _WIN32
    if (!MoveFileExA(temporary, path,
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        goto failed;
#else
    if (rename(temporary, path) != 0) goto failed;
#endif
    if (kc_embdex_file_sync_parent(path) != 0) goto failed;
    status = KC_EMBDEX_OK;
failed:
    if (file != NULL) fclose(file);
    if (status != KC_EMBDEX_OK) remove(temporary);
    free(temporary);
    return status;
}

/**
 * Recover and validate a committed delta frame.
 * @param header Frame header bytes.
 * @param frame Frame payload and footer bytes.
 * @param frame_size Payload and footer byte count.
 * @param previous Previously committed snapshot.
 * @param previous_size Previous snapshot size.
 * @param out Receives newly reconstructed snapshot.
 * @param out_size Receives its length.
 * @return KC_EMBDEX_OK or KC_EMBDEX_EFORMAT.
 */
static int kc_embdex_file_apply(const unsigned char *header,
    const unsigned char *frame, size_t frame_size,
    const unsigned char *previous, size_t previous_size,
    unsigned char **out, size_t *out_size)
{
    size_t payload_size, next_size, offset = 0, previous_end = 0;
    uint32_t count;
    unsigned char *next;
    uint64_t checksum;
    unsigned char *signed_frame;

    *out = NULL;
    if (memcmp(header, kc_embdex_frame_magic, 8) != 0 ||
        kc_embdex_file_read64(header + 8) !=
            kc_embdex_file_hash(previous, previous_size) ||
        kc_embdex_file_read64(header + 16) > SIZE_MAX ||
        kc_embdex_file_read64(header + 32) > SIZE_MAX)
        return KC_EMBDEX_EFORMAT;
    payload_size = (size_t)kc_embdex_file_read64(header + 32);
    next_size = (size_t)kc_embdex_file_read64(header + 16);
    count = kc_embdex_file_read32(header + 24);
    if (payload_size > SIZE_MAX - KC_EMBDEX_FRAME_FOOTER ||
        frame_size != payload_size + KC_EMBDEX_FRAME_FOOTER ||
        memcmp(frame + payload_size + 8,
            kc_embdex_commit_magic, 8) != 0 ||
        next_size == 0 || next_size > SIZE_MAX / 2 ||
        (next_size > previous_size && next_size - previous_size > payload_size) ||
        payload_size > SIZE_MAX - KC_EMBDEX_FRAME_HEADER - 16)
        return KC_EMBDEX_EFORMAT;
    signed_frame = (unsigned char *)malloc(
        KC_EMBDEX_FRAME_HEADER + payload_size + 16);
    if (signed_frame == NULL) return KC_EMBDEX_ENOMEM;
    memcpy(signed_frame, header, KC_EMBDEX_FRAME_HEADER);
    memcpy(signed_frame + KC_EMBDEX_FRAME_HEADER, frame,
        payload_size + 16);
    checksum = kc_embdex_file_hash(signed_frame,
        KC_EMBDEX_FRAME_HEADER + payload_size + 16);
    free(signed_frame);
    if (checksum != kc_embdex_file_read64(frame + payload_size + 16))
        return KC_EMBDEX_EFORMAT;
    next = (unsigned char *)calloc(next_size, 1);
    if (next == NULL) return KC_EMBDEX_ENOMEM;
    if (previous_size != 0)
        memcpy(next, previous,
            previous_size < next_size ? previous_size : next_size);
    for (uint32_t i = 0; i < count; i++) {
        size_t position, length;

        if (offset > payload_size || payload_size - offset < 12)
            goto invalid;
        if (kc_embdex_file_read64(frame + offset) > SIZE_MAX)
            goto invalid;
        position = (size_t)kc_embdex_file_read64(frame + offset);
        length = kc_embdex_file_read32(frame + offset + 8);
        offset += 12;
        if (position < previous_end || position > next_size ||
            length > next_size - position ||
            length > payload_size - offset) goto invalid;
        memcpy(next + position, frame + offset, length);
        offset += length;
        previous_end = position + length;
    }
    if (offset != payload_size ||
        kc_embdex_file_hash(next, next_size) !=
            kc_embdex_file_read64(frame + payload_size))
        goto invalid;
    *out = next;
    *out_size = next_size;
    return KC_EMBDEX_OK;
invalid:
    free(next);
    return KC_EMBDEX_EFORMAT;
}

/**
 * Load a portable snapshot and replay every complete valid journal frame.
 * An incomplete trailing frame leaves the previous committed state intact.
 * @param path Database path.
 * @param out Receives reconstructed binary snapshot.
 * @param size Receives reconstructed snapshot length.
 * @param committed Receives last committed file offset.
 * @param physical Receives physical file length.
 * @return KC_EMBDEX_OK or a negative status.
 */
static int kc_embdex_file_load(const char *path,
    unsigned char **out, size_t *size, long *committed, long *physical)
{
    unsigned char header[KC_EMBDEX_FILE_HEADER];
    unsigned char frame_header[KC_EMBDEX_FRAME_HEADER];
    unsigned char *current = NULL;
    size_t current_size = 0;
    FILE *file = kc_embdex_file_open(path, 0);
    int status = KC_EMBDEX_EFORMAT;

    *out = NULL;
    *size = 0;
    *committed = 0;
    *physical = 0;
    if (file == NULL)
        return errno == ENOENT ? KC_EMBDEX_OK : KC_EMBDEX_EIO;
    if (fseek(file, 0, SEEK_END) != 0) goto failed;
    *physical = ftell(file);
    if (*physical < (long)KC_EMBDEX_FILE_HEADER ||
        fseek(file, 0, SEEK_SET) != 0 ||
        fread(header, 1, sizeof(header), file) != sizeof(header))
        goto failed;
    if (memcmp(header, kc_embdex_file_magic, 8) != 0 ||
        kc_embdex_file_read32(header + 8) != 1 ||
        kc_embdex_file_read64(header + 16) > SIZE_MAX ||
        kc_embdex_file_read64(header + 16) >
            (uint64_t)(*physical - KC_EMBDEX_FILE_HEADER))
        goto failed;
    current_size = (size_t)kc_embdex_file_read64(header + 16);
    current = (unsigned char *)malloc(current_size ? current_size : 1);
    if (current == NULL) {
        status = KC_EMBDEX_ENOMEM;
        goto failed;
    }
    if (fread(current, 1, current_size, file) != current_size ||
        kc_embdex_file_hash(current, current_size) !=
            kc_embdex_file_read64(header + 24))
        goto failed;
    *committed = ftell(file);
    while (*committed < *physical) {
        size_t payload_size, frame_size;
        unsigned char *frame, *next = NULL;
        size_t next_size = 0;
        long remaining = *physical - *committed;

        if (remaining < (long)KC_EMBDEX_FRAME_HEADER) break;
        if (fread(frame_header, 1, sizeof(frame_header),
                file) != sizeof(frame_header))
            goto failed;
        status = KC_EMBDEX_EFORMAT;
        if (memcmp(frame_header, kc_embdex_frame_magic, 8) != 0 ||
            kc_embdex_file_read64(frame_header + 32) > SIZE_MAX -
                KC_EMBDEX_FRAME_FOOTER)
            goto failed;
        payload_size = (size_t)kc_embdex_file_read64(frame_header + 32);
        frame_size = payload_size + KC_EMBDEX_FRAME_FOOTER;
        if (frame_size > (size_t)remaining - KC_EMBDEX_FRAME_HEADER)
            break;
        frame = (unsigned char *)malloc(frame_size);
        if (frame == NULL) {
            status = KC_EMBDEX_ENOMEM;
            goto failed;
        }
        if (fread(frame, 1, frame_size, file) != frame_size) {
            free(frame);
            goto failed;
        }
        status = kc_embdex_file_apply(frame_header, frame, frame_size,
            current, current_size, &next, &next_size);
        free(frame);
        if (status != KC_EMBDEX_OK) goto failed;
        free(current);
        current = next;
        current_size = next_size;
        *committed = ftell(file);
    }
    if (fclose(file) != 0) {
        free(current);
        return KC_EMBDEX_EIO;
    }
    *out = current;
    *size = current_size;
    return KC_EMBDEX_OK;
failed:
    free(current);
    fclose(file);
    return status;
}

/**
 * Determine whether one page differs from the committed snapshot.
 * @param previous Previously committed bytes.
 * @param previous_size Previous byte count.
 * @param current New snapshot bytes.
 * @param offset Page starting byte.
 * @param length Page byte length.
 * @return Nonzero when the page needs a patch.
 */
static int kc_embdex_file_changed(const unsigned char *previous,
    size_t previous_size, const unsigned char *current,
    size_t offset, size_t length)
{
    if (offset > previous_size || length > previous_size - offset)
        return 1;
    return memcmp(previous + offset, current + offset, length) != 0;
}

/**
 * Encode only changed pages as one checksummed commit frame.
 * @param previous Previously committed snapshot.
 * @param previous_size Previous snapshot length.
 * @param current New complete snapshot.
 * @param current_size New snapshot length.
 * @param out Receives newly allocated frame.
 * @param size Receives encoded frame length.
 * @return KC_EMBDEX_OK or a negative status.
 */
static int kc_embdex_file_delta(const unsigned char *previous,
    size_t previous_size, const unsigned char *current,
    size_t current_size, unsigned char **out, size_t *size)
{
    size_t payload_size = 0, offset = KC_EMBDEX_FRAME_HEADER;
    size_t count = 0, total;
    unsigned char *frame;

    *out = NULL;
    *size = 0;
    for (size_t i = 0; i < current_size;) {
        size_t length = current_size - i;

        if (length > KC_EMBDEX_PAGE_SIZE) length = KC_EMBDEX_PAGE_SIZE;
        if (kc_embdex_file_changed(previous, previous_size,
                current, i, length)) {
            if (payload_size > SIZE_MAX - 12 - length)
                return KC_EMBDEX_ENOMEM;
            payload_size += 12 + length;
            count++;
        }
        i += length;
    }
    if (count > UINT32_MAX ||
        payload_size > SIZE_MAX -
            KC_EMBDEX_FRAME_HEADER - KC_EMBDEX_FRAME_FOOTER)
        return KC_EMBDEX_ENOMEM;
    total = KC_EMBDEX_FRAME_HEADER + payload_size +
        KC_EMBDEX_FRAME_FOOTER;
    frame = (unsigned char *)malloc(total);
    if (frame == NULL) return KC_EMBDEX_ENOMEM;
    memcpy(frame, kc_embdex_frame_magic, 8);
    kc_embdex_file_write64(frame + 8,
        kc_embdex_file_hash(previous, previous_size));
    kc_embdex_file_write64(frame + 16, current_size);
    kc_embdex_file_write32(frame + 24, (uint32_t)count);
    kc_embdex_file_write32(frame + 28, 0);
    kc_embdex_file_write64(frame + 32, payload_size);
    for (size_t i = 0; i < current_size;) {
        size_t length = current_size - i;

        if (length > KC_EMBDEX_PAGE_SIZE) length = KC_EMBDEX_PAGE_SIZE;
        if (kc_embdex_file_changed(previous, previous_size,
                current, i, length)) {
            kc_embdex_file_write64(frame + offset, i);
            kc_embdex_file_write32(frame + offset + 8,
                (uint32_t)length);
            memcpy(frame + offset + 12, current + i, length);
            offset += 12 + length;
        }
        i += length;
    }
    kc_embdex_file_write64(frame + offset,
        kc_embdex_file_hash(current, current_size));
    memcpy(frame + offset + 8, kc_embdex_commit_magic, 8);
    kc_embdex_file_write64(frame + offset + 16,
        kc_embdex_file_hash(frame, offset + 16));
    *out = frame;
    *size = total;
    return KC_EMBDEX_OK;
}

/**
 * Append one complete commit after the last valid durable boundary.
 * @param path Database filename.
 * @param frame Encoded commit frame.
 * @param size Frame byte count.
 * @param committed Offset of the previous complete commit.
 * @return KC_EMBDEX_OK or KC_EMBDEX_EIO.
 */
static int kc_embdex_file_append(const char *path,
    const unsigned char *frame, size_t size, long committed)
{
    FILE *file = kc_embdex_file_open(path, 1);
    int fail = 0;

    if (file == NULL) return KC_EMBDEX_EIO;
    if (kc_embdex_file_truncate(file, committed) != 0 ||
        fseek(file, committed, SEEK_SET) != 0 ||
        fwrite(frame, 1, size, file) != size ||
        kc_embdex_file_sync(file) != 0)
        fail = 1;
    if (fclose(file) != 0) fail = 1;
    return fail ? KC_EMBDEX_EIO : KC_EMBDEX_OK;
}

/**
 * Open an existing committed file or a new empty database.
 * @param out Receives database handle.
 * @param path Database path.
 * @return KC_EMBDEX_OK or a negative status.
 */
int kc_embdex_db_open_file(kc_embdex_db_t **out, const char *path)
{
    unsigned char *data = NULL;
    size_t size = 0;
    long committed, physical;
    int status;

    if (out == NULL || path == NULL || !*path)
        return KC_EMBDEX_EINVAL;
    *out = NULL;
    status = kc_embdex_file_load(path, &data, &size,
        &committed, &physical);
    if (status != KC_EMBDEX_OK) return status;
    status = kc_embdex_db_open(out, data, size);
    if (status == KC_EMBDEX_OK) {
        (*out)->file_path = kc_embdex_db_copy(path);
        if ((*out)->file_path == NULL) {
            kc_embdex_db_close(*out);
            *out = NULL;
            status = KC_EMBDEX_ENOMEM;
        } else {
            (*out)->file_size = size;
            (*out)->file_hash = kc_embdex_file_hash(data, size);
        }
    }
    free(data);
    return status;
}

/**
 * Commit one database with recoverable changed-region journal frames.
 * Periodic compaction bounds retained historical bytes.
 * @param db Database handle.
 * @param path Database path.
 * @return KC_EMBDEX_OK or a negative status.
 */
int kc_embdex_db_save(kc_embdex_db_t *db, const char *path)
{
    unsigned char *previous = NULL, *frame = NULL;
    const void *current = NULL;
    size_t previous_size = 0, current_size = 0, frame_size = 0;
    long committed = 0, physical = 0;
    kc_embdex_file_lock_t lock;
    char *saved_path;
    int status;

    if (db == NULL || path == NULL || !*path) return KC_EMBDEX_EINVAL;
    status = kc_embdex_db_export(db, &current, &current_size);
    if (status != KC_EMBDEX_OK) return status;
    saved_path = kc_embdex_db_copy(path);
    if (saved_path == NULL) return KC_EMBDEX_ENOMEM;
    status = kc_embdex_file_lock(path, &lock);
    if (status != KC_EMBDEX_OK) {
        free(saved_path);
        return status;
    }
    status = kc_embdex_file_load(path, &previous, &previous_size,
        &committed, &physical);
    if (status != KC_EMBDEX_OK) goto done;
    if (db->file_path != NULL &&
        ((previous != NULL && (previous_size != db->file_size ||
            kc_embdex_file_hash(previous, previous_size) != db->file_hash)) ||
        (previous == NULL && db->file_size != 0 &&
            strcmp(path, db->file_path) == 0))) {
        status = KC_EMBDEX_ECONFLICT;
        goto done;
    }
    if (previous == NULL) {
        status = kc_embdex_file_base(path, current, current_size);
    } else if (previous_size == current_size &&
        memcmp(previous, current, current_size) == 0) {
        status = KC_EMBDEX_OK;
    } else if (current_size <= SIZE_MAX / 4 &&
        physical > 4096 && (size_t)physical > 4 * current_size) {
        status = kc_embdex_file_base(path, current, current_size);
    } else {
        status = kc_embdex_file_delta(previous, previous_size,
            current, current_size, &frame, &frame_size);
        if (status == KC_EMBDEX_OK)
            status = kc_embdex_file_append(path, frame,
                frame_size, committed);
    }
    if (status == KC_EMBDEX_OK) {
        free(db->file_path);
        db->file_path = saved_path;
        saved_path = NULL;
        db->file_size = current_size;
        db->file_hash = kc_embdex_file_hash(current, current_size);
    }
done:
    kc_embdex_file_unlock(&lock);
    free(saved_path);
    free(frame);
    free(previous);
    return status;
}
