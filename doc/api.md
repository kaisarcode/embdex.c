# Public API

Embdex stores and searches numeric vectors in independent collections.
Applications supply the vectors to store and search.

A database contains collections. Each collection has a fixed vector
dimension, a distance metric and an optional model identifier stored as metadata.
Each Collection contains Records identified by an ID. A Record owns one
metadata document (for example a description) and can have multiple reference
texts, each with its own vector. All of this data and the collection's HNSW
index are persisted together. The application must supply vectors from a
compatible embedding space.

## JavaScript

```js
import {embdex} from "./libembdex.js";

const db = embdex.database();
db.collection("items", {dimension: 3, metric: 1});

db.meta("items", "item-1", {description: "Example record"});
db.set("items", "item-1", "First reference",
    new Float32Array([1, 0, 0]));
db.set("items", "item-1", "Another reference",
    new Float32Array([0.9, 0.1, 0]));

const results = db.search("items", new Float32Array([1, 0, 0]), {
    limit: 5
});
const metadata = db.meta("items", "item-1");
const references = db.get("items", "item-1");
const page = db.records("items", {limit: 20, offset: 0});
const filtered = db.records("items", {
    limit: 10, filter: {description: "Example record"}
});
const candidates = db.search("items", new Float32Array([1, 0, 0]), {
    limit: 5, filter: {description: "Example record"}
});
db.del("items", "item-1");

const snapshot = db.export();
db.close();

const restored = embdex.database(snapshot);
restored.close();
```

`search(collection, vector, options)` returns reference records ordered
by similarity, with their IDs, references, coordinates and scores.
`get` returns the references of one Record. `meta(collection, id)`
returns its metadata object or null. To replace metadata, pass an object as
the third argument; passing null removes metadata without removing vectors.
`del` removes the Record, all its references and its metadata. The optional
search threshold follows the collection's distance metric. The low-level
search returns reference matches; consumers can group them by Record ID,
preserving the best similarity score.

`records(collection, {limit, offset, filter})` lists distinct Record IDs
in lexical order. It returns `{total, limit, offset, records}`, where
each Record has `id`, `metadata` and a reference count. `limit`
defaults to 20, `offset` defaults to 0, and `total` counts all matches
before pagination. `filter` is an optional JSON metadata equality object.
Both `records` and vector `search` accept the same filter conditions.
The filter matches each supplied field against the corresponding stored
metadata value and ignores unrelated metadata fields.

The database also provides `collections()`, `dimension(name)` and
`metric(name)`. `embdex.version()` returns the library build version.

## C

Include `libembdex.h`; metric constants are declared by `libhnsw.h`.
The public types and operations are:

```c
typedef struct kc_embdex_db kc_embdex_db_t;

typedef struct {
    const char *id;
    const char *reference;
    const float *vector;
    size_t dimension;
} kc_embdex_entry_t;

typedef int (*kc_embdex_entry_fn)(
    const kc_embdex_entry_t *entry, double score, void *userdata);

typedef struct {
    const char *id;
    const char *metadata;
    size_t references;
} kc_embdex_record_t;

typedef int (*kc_embdex_record_fn)(
    const kc_embdex_record_t *record, void *userdata);

int kc_embdex_db_open(kc_embdex_db_t **out,
    const void *data, size_t size);
int kc_embdex_db_collection(kc_embdex_db_t *db,
    const char *name, const char *model, size_t dimension, int metric);
int kc_embdex_db_set(kc_embdex_db_t *db,
    const char *collection, const char *id,
    const char *reference, const float *vector);
int kc_embdex_db_meta_set(kc_embdex_db_t *db,
    const char *collection, const char *id, const char *json);
int kc_embdex_db_meta_get(const kc_embdex_db_t *db,
    const char *collection, const char *id, const char **out);
int kc_embdex_db_records(const kc_embdex_db_t *db,
    const char *collection, const char *filter,
    size_t offset, size_t limit, kc_embdex_record_fn callback,
    void *userdata, size_t *total);
int kc_embdex_db_search(const kc_embdex_db_t *db,
    const char *collection, const float *vector,
    size_t limit, double threshold, const char *filter,
    kc_embdex_entry_fn callback, void *userdata);
int kc_embdex_db_get(const kc_embdex_db_t *db,
    const char *collection, const char *id,
    kc_embdex_entry_fn callback, void *userdata);
int kc_embdex_db_del(kc_embdex_db_t *db,
    const char *collection, const char *id);
int kc_embdex_db_export(kc_embdex_db_t *db,
    const void **data, size_t *size);
int kc_embdex_db_open_file(kc_embdex_db_t **out, const char *path);
int kc_embdex_db_save(kc_embdex_db_t *db, const char *path);
void kc_embdex_db_close(kc_embdex_db_t *db);
```

`kc_embdex_db_export` returns borrowed bytes valid until the next export
or close. The caller must keep input vectors alive until the corresponding
call returns. Stored references and vectors are copied into database-owned
storage. Search/get callback data is borrowed during the callback.
Metadata returned by `kc_embdex_db_meta_get` is borrowed until the next
collection mutation or close. The native API accepts a caller-supplied JSON document.

The optional model string identifies the vector space associated with a
collection. In C, pass NULL when no model identifier is needed.

Native file handles retain their last observed committed snapshot.
If another writer commits first, `kc_embdex_db_save` returns
`KC_EMBDEX_ECONFLICT` without replacing the newer snapshot. Reopen the
database, reapply the intended change, and save again. An in-memory
snapshot opened through `kc_embdex_db_open` can be explicitly saved as
a replacement of a destination file.

See [database format and consistency](database-format.md) for file
ownership, locking and persistence guarantees.
