/**
 * test.c - Embdex vector-only public contract tests.
 * No embedding provider is linked or required.
 *
 * Author: KaisarCode
 * Website: https://kaisarcode.com
 * License: https://www.gnu.org/licenses/lgpl-3.0.html
 */
#include "libembdex.h"
#include "libhnsw.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int count = 0;
static int failure = 0;
static int passed = 0;

/**
 * Validate one paginated logical Record.
 * @param record Borrowed Record summary.
 * @param ctx Expected Record ID.
 * @return Zero to continue enumeration.
 */
static int receive_record(const kc_embdex_record_t *record, void *ctx)
{
    const char *id = ctx;

    if (record == NULL || record->id == NULL ||
        record->metadata == NULL ||
        (id != NULL && strcmp(record->id, id) != 0) ||
        record->references !=
            (strcmp(record->id, "alpha") == 0 ? 2U : 1U))
        failure = 1;
    count++;
    return 0;
}

/**
 * Validate one database search result.
 * @return Zero to continue enumeration.
 */
static int receive(const kc_embdex_entry_t *entry, double score, void *ctx)
{
    const char *id = ctx;
    if (entry == NULL || entry->id == NULL ||
        entry->vector == NULL || entry->dimension != 3 ||
        (id != NULL && strcmp(entry->id, id) != 0) ||
        !isfinite(score)) failure = 1;
    count++;
    return 0;
}

/**
 * Assert a test condition or terminate the test.
 * @return void
 */
static void require(int condition, const char *name)
{
    if (!condition) {
        fprintf(stderr, "[FAIL] %s\n", name);
        exit(1);
    }
    passed++;
    printf("[PASS] %s\n", name);
}

/**
 * Run the Embdex public contract tests.
 * @return Process exit status.
 */
int main(void)
{
    kc_embdex_db_t *db = NULL, *copy = NULL;
    const void *blob = NULL;
    const char *metadata = NULL;
    size_t size = 0;
    const float a[3] = {1, 0, 0}, b[3] = {0, 1, 0};
    require(strcmp(kc_embdex_version(), KC_TEST_VERSION) == 0,
        "Native version matches manifest");
    require(kc_embdex_db_open(&db, NULL, 0) == KC_EMBDEX_OK,
        "Open empty vector database");
    require(kc_embdex_db_collection(db, "a", NULL, 3,
        KC_HNSW_METRIC_COSINE) == KC_EMBDEX_OK &&
        kc_embdex_db_collection(db, "b", "model-b", 3,
        KC_HNSW_METRIC_COSINE) == KC_EMBDEX_OK &&
        kc_embdex_db_collection_count(db) == 2 &&
        kc_embdex_db_dimension(db, "a") == 3,
        "Independent collections with caller-defined vector spaces");
    require(kc_embdex_db_set(db, "a", "alpha", "First", a) == KC_EMBDEX_OK &&
        kc_embdex_db_set(db, "a", "alpha", "Second", b) == KC_EMBDEX_OK &&
        kc_embdex_db_set(db, "b", "beta", "Other", b) == KC_EMBDEX_OK,
        "Store supplied vectors without an embedding model");
    require(kc_embdex_db_meta_set(db, "a", "alpha",
        "{\"description\":\"First record\"}") == KC_EMBDEX_OK &&
        kc_embdex_db_meta_set(db, "b", "beta",
            "{\"description\":\"Another record\"}") == KC_EMBDEX_OK &&
        kc_embdex_db_meta_get(db, "a", "alpha", &metadata) ==
            KC_EMBDEX_OK && metadata != NULL &&
        strcmp(metadata, "{\"description\":\"First record\"}") == 0,
        "Store metadata once per record and collection");
    require(kc_embdex_db_meta_set(db, "a", "alpha", "invalid") ==
        KC_EMBDEX_EINVAL &&
        kc_embdex_db_meta_set(db, "a", "alpha", "[]") ==
            KC_EMBDEX_EINVAL &&
        kc_embdex_db_meta_get(db, "a", "alpha", &metadata) ==
            KC_EMBDEX_OK && metadata != NULL &&
        strcmp(metadata, "{\"description\":\"First record\"}") == 0,
        "Reject malformed Record metadata without changing stored data");
    require(kc_embdex_db_meta_get(db, "a", "missing", &metadata) ==
        KC_EMBDEX_OK && metadata == NULL &&
        kc_embdex_db_meta_get(db, "a", "beta", &metadata) ==
            KC_EMBDEX_OK && metadata == NULL,
        "Missing metadata and IDs from other collections are isolated");
    count = 0;
    require(kc_embdex_db_get(db, "a", "alpha", receive, "alpha") ==
        KC_EMBDEX_OK && count == 2 && !failure,
        "Retrieve multiple references of one record");
    count = 0;
    require(kc_embdex_db_search(db, "a", a, 5, -INFINITY, NULL, receive, NULL) ==
        KC_EMBDEX_OK && count == 2 && !failure,
        "Vector search only within requested collection");
    require(kc_embdex_db_set(db, "a", "gamma", "Third", a) ==
        KC_EMBDEX_OK &&
        kc_embdex_db_meta_set(db, "a", "gamma",
            "{\"category\":\"application\",\"rank\":2}") ==
            KC_EMBDEX_OK,
        "Additional Record has independent metadata");
    {
        size_t total = 0;

        count = 0;
        require(kc_embdex_db_records(db, "a", NULL, 0, 1,
            receive_record, "alpha", &total) == KC_EMBDEX_OK &&
            total == 2 && count == 1 && !failure,
            "List first page in stable Record ID order");
        count = 0;
        require(kc_embdex_db_records(db, "a", NULL, 1, 1,
            receive_record, "gamma", &total) == KC_EMBDEX_OK &&
            total == 2 && count == 1 && !failure,
            "Skip records using offset");
        count = 0;
        require(kc_embdex_db_records(db, "a",
            "{\"category\":\"application\"}", 0, 20,
            receive_record, "gamma", &total) == KC_EMBDEX_OK &&
            total == 1 && count == 1 && !failure,
            "Filter Record metadata before paginating");
        count = 0;
        require(kc_embdex_db_records(db, "a",
            "{\"rank\":2}", 0, 0,
            receive_record, NULL, &total) == KC_EMBDEX_OK &&
            total == 1 && count == 0,
            "Limit zero returns total without page entries");
        require(kc_embdex_db_records(db, "a", "invalid", 0, 20,
            receive_record, NULL, &total) == KC_EMBDEX_EINVAL,
            "Reject malformed metadata filter");
        count = 0;
        require(kc_embdex_db_search(db, "a", a, 5, -INFINITY,
            "{\"category\":\"application\"}", receive, "gamma") ==
            KC_EMBDEX_OK && count == 1 && !failure,
            "Filter ANN search references by Record metadata");
    }
    require(kc_embdex_db_export(db, &blob, &size) == KC_EMBDEX_OK &&
        blob != NULL && size > 24 &&
        kc_embdex_db_open(&copy, blob, size) == KC_EMBDEX_OK,
        "Portable database snapshot round-trip");
    require(kc_embdex_db_meta_get(copy, "a", "alpha", &metadata) ==
        KC_EMBDEX_OK && metadata != NULL &&
        strcmp(metadata, "{\"description\":\"First record\"}") == 0,
        "Record metadata survives binary export and restore");
    count = 0;
    require(kc_embdex_db_search(copy, "b", b, 5, -INFINITY, NULL, receive,
        "beta") == KC_EMBDEX_OK && count == 1 && !failure,
        "Restore independently indexed collections");
    require(kc_embdex_db_del(copy, "a", "alpha") == KC_EMBDEX_OK,
        "Delete a logical ID");
    count = 0;
    require(kc_embdex_db_get(copy, "a", "alpha", receive, NULL) ==
        KC_EMBDEX_OK && count == 0,
        "Deleted references absent");
    require(kc_embdex_db_meta_get(copy, "a", "alpha", &metadata) ==
        KC_EMBDEX_OK && metadata == NULL &&
        kc_embdex_db_meta_get(copy, "b", "beta", &metadata) ==
            KC_EMBDEX_OK && metadata != NULL &&
        strcmp(metadata, "{\"description\":\"Another record\"}") == 0,
        "Deleting a record removes its metadata without affecting another");
    require(kc_embdex_db_meta_set(copy, "b", "beta", NULL) == KC_EMBDEX_OK &&
        kc_embdex_db_meta_get(copy, "b", "beta", &metadata) ==
            KC_EMBDEX_OK && metadata == NULL,
        "Removing metadata leaves the vector record intact");
    count = 0;
    require(kc_embdex_db_get(copy, "b", "beta", receive, "beta") ==
        KC_EMBDEX_OK && count == 1 && !failure,
        "Vector references remain after metadata removal");
    kc_embdex_db_close(copy);
    kc_embdex_db_close(db);
    printf("%d passed, 0 failed\n", passed);
    return 0;
}
