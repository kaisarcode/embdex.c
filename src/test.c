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
static int test_case_total = 33;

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
 * Assert a contract and report its numbered case result.
 * @param condition Nonzero when the expectation passed.
 * @param name Test case name.
 * @param detail Behavior covered by the case.
 * @return None.
 */
static void require(int condition, const char *name, const char *detail)
{
    if (!condition) {
        fflush(stdout);
        fprintf(stderr, "[%d/%d] [FAIL] %s: %s\n", passed + 1,
            test_case_total, name, detail);
        fprintf(stderr, "%d passed, 1 failed\n", passed);
        exit(1);
    }
    passed++;
    printf("[%d/%d] [PASS] %s: %s\n", passed, test_case_total,
        name, detail);
}

/**
 * Write a complete binary fixture to a test file.
 * @param path Test filename.
 * @param data Bytes to write.
 * @param size Byte count.
 * @return Nonzero on success.
 */
static int write_fixture(const char *path, const void *data, size_t size)
{
    FILE *file = fopen(path, "wb");
    int ok;

    if (file == NULL) return 0;
    ok = fwrite(data, 1, size, file) == size;
    return fclose(file) == 0 && ok;
}

/**
 * Read a complete binary fixture for corruption and recovery checks.
 * @param path Test filename.
 * @param size Receives the byte count.
 * @return Owned bytes, or NULL on failure.
 */
static unsigned char *read_fixture(const char *path, size_t *size)
{
    FILE *file = fopen(path, "rb");
    unsigned char *bytes = NULL;
    long length;

    *size = 0;
    if (file == NULL) return NULL;
    if (fseek(file, 0, SEEK_END) != 0 ||
        (length = ftell(file)) <= 0 ||
        fseek(file, 0, SEEK_SET) != 0) goto done;
    bytes = malloc((size_t)length);
    if (bytes != NULL &&
        fread(bytes, 1, (size_t)length, file) == (size_t)length) {
        *size = (size_t)length;
    } else {
        free(bytes);
        bytes = NULL;
    }
done:
    fclose(file);
    return bytes;
}

/**
 * Exercise native file ownership, journal recovery and commit conflicts.
 * @return void
 */
static void file_cases(void)
{
    kc_embdex_db_t *left = NULL, *right = NULL, *reopened = NULL;
    unsigned char *bytes;
    const float vector[3] = {1, 0, 0};
    const char sentinel[] = "unrelated data";
    size_t size = 0;
    const char *paths[] = {"file-test.bin", "file-test.bin.tmp",
        "file-test.bin.embdex.lock", "file-incomplete.bin",
        "file-corrupt.bin", "file-missing.bin",
        "file-missing.bin.embdex.lock", "file-copy.bin",
        "file-copy.bin.embdex.lock"};
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++)
        remove(paths[i]);

    require(write_fixture("file-test.bin.tmp", sentinel, sizeof(sentinel)) &&
        kc_embdex_db_open_file(&left, "file-test.bin") == KC_EMBDEX_OK &&
        kc_embdex_db_collection(left, "test", NULL, 3,
            KC_HNSW_METRIC_COSINE) == KC_EMBDEX_OK &&
        kc_embdex_db_set(left, "test", "initial", "Initial", vector) == KC_EMBDEX_OK &&
        kc_embdex_db_save(left, "file-test.bin") == KC_EMBDEX_OK,
        "file_create",
        "Save an independent portable database");

    bytes = read_fixture("file-test.bin.tmp", &size);
    require(bytes != NULL && size == sizeof(sentinel) &&
        memcmp(bytes, sentinel, size) == 0,
        "file_temporary", "Preserve preexisting neighboring files");
    free(bytes);

    require(kc_embdex_db_open_file(&right, "file-test.bin") == KC_EMBDEX_OK &&
        kc_embdex_db_set(left, "test", "fresh", "Fresh", vector) == KC_EMBDEX_OK &&
        kc_embdex_db_save(left, "file-test.bin") == KC_EMBDEX_OK,
        "file_commit", "Commit a new reference through the current handle");

    count = 0;
    require(kc_embdex_db_set(right, "test", "stale", "Stale", vector) == KC_EMBDEX_OK &&
        kc_embdex_db_save(right, "file-test.bin") == KC_EMBDEX_ECONFLICT &&
        kc_embdex_db_open_file(&reopened, "file-test.bin") == KC_EMBDEX_OK &&
        kc_embdex_db_get(reopened, "test", "fresh", receive, "fresh") == KC_EMBDEX_OK &&
        count == 1 && !failure,
        "file_conflict", "Reject a stale save without losing the committed reference");
    kc_embdex_db_close(reopened);
    reopened = NULL;

    bytes = read_fixture("file-test.bin", &size);
    count = 0;
    require(bytes != NULL && size > 1 &&
        write_fixture("file-incomplete.bin", bytes, size - 1) &&
        kc_embdex_db_open_file(&reopened, "file-incomplete.bin") == KC_EMBDEX_OK &&
        kc_embdex_db_get(reopened, "test", "initial", receive, "initial") == KC_EMBDEX_OK &&
        count == 1 && !failure,
        "file_recover", "Restore the previous snapshot after a torn final frame");
    count = 0;
    require(kc_embdex_db_get(reopened, "test", "fresh", receive, NULL) == KC_EMBDEX_OK &&
        count == 0, "file_recover_boundary", "Do not expose a partially committed reference");
    kc_embdex_db_close(reopened);
    reopened = NULL;

    bytes[size - 1] ^= 1;
    require(write_fixture("file-corrupt.bin", bytes, size) &&
        kc_embdex_db_open_file(&reopened, "file-corrupt.bin") == KC_EMBDEX_EFORMAT &&
        reopened == NULL, "file_corruption", "Reject a corrupt complete commit");
    free(bytes);

    require(kc_embdex_db_save(left, "file-copy.bin") == KC_EMBDEX_OK &&
        remove("file-copy.bin") == 0 &&
        kc_embdex_db_save(left, "file-copy.bin") == KC_EMBDEX_ECONFLICT,
        "file_copy", "Save a new copy but do not recreate a removed loaded file");
    kc_embdex_db_close(left);
    kc_embdex_db_close(right);
    left = right = NULL;

    require(kc_embdex_db_open_file(&left, "file-missing.bin") == KC_EMBDEX_OK &&
        kc_embdex_db_open_file(&right, "file-missing.bin") == KC_EMBDEX_OK &&
        kc_embdex_db_save(left, "file-missing.bin") == KC_EMBDEX_OK &&
        kc_embdex_db_save(right, "file-missing.bin") == KC_EMBDEX_ECONFLICT,
        "file_create_conflict", "Reject a stale create after another writer creates the file");
    kc_embdex_db_close(left);
    kc_embdex_db_close(right);
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++)
        remove(paths[i]);
}

/**
 * Run the Embdex public contract tests.
 * @param argc Argument count.
 * @param argv Argument vector.
 * @return Process exit status.
 */
int main(int argc, char **argv)
{
    kc_embdex_db_t *db = NULL, *copy = NULL;
    const void *blob = NULL;
    const char *metadata = NULL;
    size_t size = 0;
    const float a[3] = {1, 0, 0}, b[3] = {0, 1, 0};
    int combined = 0;

    if (argc > 2 || (argc == 2 && strcmp(argv[1], "all") != 0 &&
        strcmp(argv[1], "combined") != 0)) {
        fprintf(stderr, "Usage: embdex-test [all|combined]\n");
        return 2;
    }
    combined = argc == 2 && strcmp(argv[1], "combined") == 0;
    if (combined) test_case_total++;
    require(strcmp(kc_embdex_version(), KC_TEST_VERSION) == 0,
        "version",
        "Native version matches manifest");
    require(kc_embdex_db_open(&db, NULL, 0) == KC_EMBDEX_OK,
        "open",
        "Open empty vector database");
    require(kc_embdex_db_collection(db, "a", NULL, 3,
        KC_HNSW_METRIC_COSINE) == KC_EMBDEX_OK &&
        kc_embdex_db_collection(db, "b", "model-b", 3,
        KC_HNSW_METRIC_COSINE) == KC_EMBDEX_OK &&
        kc_embdex_db_collection_count(db) == 2 &&
        kc_embdex_db_dimension(db, "a") == 3,
        "collections",
        "Independent collections with caller-defined vector spaces");
    require(kc_embdex_db_set(db, "a", "alpha", "First", a) == KC_EMBDEX_OK &&
        kc_embdex_db_set(db, "a", "alpha", "Second", b) == KC_EMBDEX_OK &&
        kc_embdex_db_set(db, "b", "beta", "Other", b) == KC_EMBDEX_OK,
        "set",
        "Store supplied vectors without an embedding model");
    require(kc_embdex_db_meta_set(db, "a", "alpha",
        "{\"description\":\"First record\"}") == KC_EMBDEX_OK &&
        kc_embdex_db_meta_set(db, "b", "beta",
            "{\"description\":\"Another record\"}") == KC_EMBDEX_OK &&
        kc_embdex_db_meta_get(db, "a", "alpha", &metadata) ==
            KC_EMBDEX_OK && metadata != NULL &&
        strcmp(metadata, "{\"description\":\"First record\"}") == 0,
        "metadata_set",
        "Store metadata once per record and collection");
    require(kc_embdex_db_meta_set(db, "a", "alpha", "invalid") ==
        KC_EMBDEX_EINVAL &&
        kc_embdex_db_meta_set(db, "a", "alpha", "[]") ==
            KC_EMBDEX_EINVAL &&
        kc_embdex_db_meta_get(db, "a", "alpha", &metadata) ==
            KC_EMBDEX_OK && metadata != NULL &&
        strcmp(metadata, "{\"description\":\"First record\"}") == 0,
        "metadata_invalid",
        "Reject malformed Record metadata without changing stored data");
    require(kc_embdex_db_meta_get(db, "a", "missing", &metadata) ==
        KC_EMBDEX_OK && metadata == NULL &&
        kc_embdex_db_meta_get(db, "a", "beta", &metadata) ==
            KC_EMBDEX_OK && metadata == NULL,
        "metadata_missing",
        "Missing metadata and IDs from other collections are isolated");
    count = 0;
    require(kc_embdex_db_get(db, "a", "alpha", receive, "alpha") ==
        KC_EMBDEX_OK && count == 2 && !failure,
        "get",
        "Retrieve multiple references of one record");
    count = 0;
    require(kc_embdex_db_search(db, "a", a, 5, -INFINITY, NULL, receive, NULL) ==
        KC_EMBDEX_OK && count == 2 && !failure,
        "search",
        "Vector search only within requested collection");
    require(kc_embdex_db_set(db, "a", "gamma", "Third", a) ==
        KC_EMBDEX_OK &&
        kc_embdex_db_meta_set(db, "a", "gamma",
            "{\"category\":\"application\",\"rank\":2}") ==
            KC_EMBDEX_OK,
        "record_metadata",
        "Additional Record has independent metadata");
    {
        size_t total = 0;

        count = 0;
        require(kc_embdex_db_records(db, "a", NULL, 0, 1,
            receive_record, "alpha", &total) == KC_EMBDEX_OK &&
            total == 2 && count == 1 && !failure,
        "records_page",
        "List first page in stable Record ID order");
        count = 0;
        require(kc_embdex_db_records(db, "a", NULL, 1, 1,
            receive_record, "gamma", &total) == KC_EMBDEX_OK &&
            total == 2 && count == 1 && !failure,
        "records_offset",
        "Skip records using offset");
        count = 0;
        require(kc_embdex_db_records(db, "a",
            "{\"category\":\"application\"}", 0, 20,
            receive_record, "gamma", &total) == KC_EMBDEX_OK &&
            total == 1 && count == 1 && !failure,
        "records_filter",
        "Filter Record metadata before paginating");
        count = 0;
        require(kc_embdex_db_records(db, "a",
            "{\"rank\":2}", 0, 0,
            receive_record, NULL, &total) == KC_EMBDEX_OK &&
            total == 1 && count == 0,
        "records_limit",
        "Limit zero returns total without page entries");
        require(kc_embdex_db_records(db, "a", "invalid", 0, 20,
            receive_record, NULL, &total) == KC_EMBDEX_EINVAL,
        "records_filter_invalid",
        "Reject malformed metadata filter");
        count = 0;
        require(kc_embdex_db_search(db, "a", a, 5, -INFINITY,
            "{\"category\":\"application\"}", receive, "gamma") ==
            KC_EMBDEX_OK && count == 1 && !failure,
        "search_filter",
        "Filter ANN search references by Record metadata");
    }
    require(kc_embdex_db_export(db, &blob, &size) == KC_EMBDEX_OK &&
        blob != NULL && size > 24 &&
        kc_embdex_db_open(&copy, blob, size) == KC_EMBDEX_OK,
        "export",
        "Portable database snapshot round-trip");
    require(kc_embdex_db_meta_get(copy, "a", "alpha", &metadata) ==
        KC_EMBDEX_OK && metadata != NULL &&
        strcmp(metadata, "{\"description\":\"First record\"}") == 0,
        "export_metadata",
        "Record metadata survives binary export and restore");
    count = 0;
    require(kc_embdex_db_search(copy, "b", b, 5, -INFINITY, NULL, receive,
        "beta") == KC_EMBDEX_OK && count == 1 && !failure,
        "export_collections",
        "Restore independently indexed collections");
    require(kc_embdex_db_del(copy, "a", "alpha") == KC_EMBDEX_OK,
        "delete",
        "Delete a logical ID");
    count = 0;
    require(kc_embdex_db_get(copy, "a", "alpha", receive, NULL) ==
        KC_EMBDEX_OK && count == 0,
        "get_deleted",
        "Deleted references absent");
    require(kc_embdex_db_meta_get(copy, "a", "alpha", &metadata) ==
        KC_EMBDEX_OK && metadata == NULL &&
        kc_embdex_db_meta_get(copy, "b", "beta", &metadata) ==
            KC_EMBDEX_OK && metadata != NULL &&
        strcmp(metadata, "{\"description\":\"Another record\"}") == 0,
        "delete_metadata",
        "Deleting a record removes its metadata without affecting another");
    require(kc_embdex_db_meta_set(copy, "b", "beta", NULL) == KC_EMBDEX_OK &&
        kc_embdex_db_meta_get(copy, "b", "beta", &metadata) ==
            KC_EMBDEX_OK && metadata == NULL,
        "metadata_remove",
        "Removing metadata leaves the vector record intact");
    count = 0;
    require(kc_embdex_db_get(copy, "b", "beta", receive, "beta") ==
        KC_EMBDEX_OK && count == 1 && !failure,
        "get_after_metadata_remove",
        "Vector references remain after metadata removal");
    kc_embdex_db_close(copy);
    kc_embdex_db_close(db);
    file_cases();
    if (!combined) printf("%d passed, 0 failed\n", passed);
    return 0;
}
