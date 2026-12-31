# CLI

Embdex manages portable vector databases from the command line. Each
command takes the database file as its only positional argument; options
identify the Collection, Record and data being operated on. Embdex never
generates embeddings: vectors come from the application.

## Create and update

```sh
embdex new database.bin
embdex new database.bin --collection products --dimension 3
embdex set database.bin --collection products --id shoes \
  --reference "Running shoes" --vector 1,0,0 \
  --metadata '{"description":"Light running shoes","type":"footwear"}'
embdex set database.bin --collection products --id boots \
  --reference "Hiking boots" --vector 0,1,0 \
  --metadata '{"type":"outdoor"}'
```

Run `new` without a Collection to initialize a missing database. It
does not clear an existing database.

A Collection declares its fixed vector dimension and distance metric.
The default metric is cosine; use `--metric inner` or `--metric l2` when
needed. `--model <name>` optionally stores a model identifier without
loading or invoking that model. Each Record has a unique ID within its
Collection, optional JSON metadata and multiple vectorized references.

`set` with only `--metadata` updates a Record's JSON metadata without
modifying its references. Metadata is a JSON object, stored once per ID
and included in the binary database:

```sh
embdex set database.bin --collection products --id shoes \
  --metadata '{"type":"sportswear","description":"Updated"}'
```

## Read and paginate

```sh
embdex get database.bin
embdex get database.bin --collection products
embdex get database.bin --collection products --limit 20 --offset 20
embdex get database.bin --collection products --id shoes
```

The first command lists Collection names as a JSON array. A Collection
listing returns `{total, limit, offset, records}`, where each Record
summary has an `id`, `metadata` and numeric `references` count.
The default page has 20 Records. IDs are ordered lexically and
pagination applies after filtering. The total counts all matching IDs
before pagination. Passing `--id` returns the complete Record as
`{id, metadata, references}`, including the stored text and vector of
each reference.

Filter by one or more metadata fields using a JSON object. All supplied
fields must have matching values; unrelated stored fields are ignored.
Filters use JSON equality, not full-text search or arbitrary expressions:

```sh
embdex get database.bin --collection products \
  --filter '{"type":"sportswear"}' --limit 10
```

A Record without metadata does not match a nonempty filter. Collections
and individual Records are retrieved without pagination or filtering.

## Search

```sh
embdex search database.bin --collection products --vector 1,0,0
embdex search database.bin --collection products --vector 1,0,0 \
  --filter '{"type":"sportswear"}' --limit 5 --threshold 0.5
```

Search returns ranked reference matches as a JSON array, with Record IDs,
text references, vector coordinates and metric-specific scores.
The default search limit is 10. Filtering uses Record metadata, with
the filter applied during candidate retrieval. The threshold is
interpreted according to the Collection's distance metric.

## Delete

```sh
embdex del database.bin --collection products --id shoes --metadata
embdex del database.bin --collection products --id boots
```

The first command deletes only metadata; the second removes the Record,
including its metadata and every reference.

If another writer commits after a command opens the file, the write
fails with a conflict instead of overwriting newer data. Re-run the
intended command against the latest state.

Use `embdex --help` for all options.
