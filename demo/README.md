# Embdex playground

Try Embdex with real text records in your browser. Load a dataset, search by
meaning, add or replace entries, retrieve and delete records, and see how long
each operation takes. Run the included evaluation cases to measure retrieval
quality and response times. No server or Python is required.

The playground uses prepared Embdex example databases. Both already contain
text references, vectors, and their HNSW indexes, so opening the demo does
not rebuild the database. The `libemb` WebAssembly model remains available
for new search queries and inserted records.

## Run

From the repository root, use the standard build, test, and distribution
scripts:

```sh
./scripts/build.sh embdex
./scripts/test.sh embdex
./scripts/dist.sh embdex
```

The Embdex library depends on precompiled `libhnsw`, `libkv`, and `libmmap`.
The playground uses `libemb` separately to generate example vectors. To
refresh those demo-only assets after building Embdex, run `make demo-assets`
from `proj/embdex.c`. This copies `libemb.js`, `libemb.mjs` and
`libemb.wasm` from `KCDIST_DIR/wasm-wasm32/`. Building the Embdex library
itself never requires `libemb`.

The prepared example files include Record descriptions and the complete
HNSW topology in each `.bin`, so a loaded database is self-contained.
The prepared example files live at `demo/databases/en.bin` and
`demo/databases/es.bin`. Each database should contain five independent
collections (`data`, `documents`, `planning`, `interface`, and
`storage`) rather than one language-wide collection. To migrate the previous
single-collection snapshots using their **existing vectors**:

```sh
node demo/test-collections.mjs
node demo/pack-databases.mjs
```

Run this after `make wasm/wasm32` refreshes the Embdex WASM runtime
with metadata support. The packer preserves reference vectors already
present in the input database
and builds a separate index for each collection. It works with both legacy
single-collection snapshots and already partitioned snapshots; it also applies
the current curated reference list, dropping removed redundant references.
It cannot add an entirely new reference without first generating that vector.

Commit the updated `.bin` files so the published playground opens them
directly. As a transitional fallback, the browser can repartition older
single-collection files in memory, but that requires index construction on
load. If either file is missing, the page shows an error.

Serve the demo over HTTP:

```sh
cd demo
python3 -m http.server 8000
```

Open [http://localhost:8000](http://localhost:8000), or use another free
port if 8000 is occupied.

## Try Embdex

The prepared English database loads automatically when the page opens, and
the first sample search runs as soon as it is ready. The **Search**,
**Benchmark**, **Records**, and **Data** tabs provide the playground's
operations without a separate setup step. The **Data** tab lets visitors
import or export a database without knowing its internal collection names.
The example databases are `demo/databases/en.bin` and
`demo/databases/es.bin`. Selecting another language loads that database
automatically; exporting saves the currently active database.

Use **Search** to find entries by meaning. Each result shows a **Record ID**,
its stored description and its similarity score. Multiple reference phrases
can point to the same Record, but only the best-ranked match for each ID is
shown. Top results means distinct Records. The timing separates embedding
the query from retrieving vectors. The playground generates or reuses the
query vector through libemb and passes it to Embdex's vector search.

In **Records**, enter an ID and reference text:

- **Add entry** inserts a reference. Another reference with the same ID is
    associated with that existing record.
- **Replace entry** replaces all references for that ID with the new text.
    The demo stages a full database snapshot and publishes the replacement
    only after it succeeds. Its reported replacement time includes this staging
    cost and is not the cost of a single low-level vector update.
- **Get entry** shows all references for that ID.
- **Delete entry** deletes the ID and all its references.

Operations show their measured times. Changes are immediately reflected in
subsequent searches. **Export database** saves a portable snapshot; **Import
database** opens one automatically, without requiring a collection name.
Browser changes are in memory until exported.

## Benchmarks

The **Benchmark** tab evaluates the same Record-level results exposed by the
**Search** button. Select a language and collection, then click **Run
benchmark**. The benchmark retrieves the five highest-ranked **distinct
Record IDs** for each held-out query and marks **Pass** when all expected
IDs appear. **Miss** means at least one expected ID was not returned even
after repeated references were consolidated.

The report distinguishes **Top-1** (the first result has the expected ID)
from **Returned in top 5**. It measures search latency over 1, 3, or 5 repeats
and can be downloaded as JSON. The benchmark uses a separate copy of the
active database so it cannot modify search data.

Queries expecting no results are excluded from this retrieval benchmark:
unthresholded nearest-neighbor search returns its closest references even
for unrelated input, so it cannot correctly score rejection cases. Application
thresholds and rejection rules are not used to mark search results as failures.

Each evaluated query expects one Record ID from the selected Collection.
Multi-span and compound multi-command cases are excluded: segmenting a
sentence, matching token windows and resolving command order belong to
applications that opt into that behavior, for example by composing `libngram`
with Embdex searches. Embdex itself does not depend on `libngram`.
See [Preparing corpora](../doc/data-preparation.md).

## Corpus changes and reproducible comparisons

The two corpus sources were conservatively reduced by removing a handful of
near-duplicate reference phrases. The evaluation now contains 168
single-record or negative cases per language, excluding 32 compound
multi-command cases. This is a **candidate optimization**, not a verified
improvement. Retain the previous benchmark JSON reports, regenerate both
prepared databases, and compare positive accuracy, false positives, candidate
recall, per-category failures, first-pass latency and repeated-query latency
across every collection. Revert any reference removal that causes a regression
without a worthwhile benefit. Do not add held-out queries as new references
merely to improve the score.

The playground caches up to 256 recently generated query vectors in
memory. This cache belongs to the playground, not to Embdex, and is not
exported with the database.

## What the timings mean

Measurements use `performance.now()` inside the worker, excluding rendering.
They include the JavaScript-to-WASM API call overhead and any work done by
that call. Search timings distinguish query embedding from indexed lookup.
Indexing time covers text embedding and incremental insertion for the dataset.
These measurements are browser-level observations, not native disk durability
or hardware-independent performance guarantees.

The current database API accepts caller-supplied vectors; `libemb` is used
here as one concrete embedding provider. Embdex does not require it for
arbitrary numerical-vector collections.
