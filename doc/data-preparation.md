# Preparing corpora

A corpus contains logical Records within a Collection. Each Record has
an ID, metadata and one or more reference phrases. The application generates
a vector for each reference and stores that vector in the Collection. Embdex
never generates embeddings itself. The objective is **the smallest
representative set of references that retrieves the intended associations
reliably**, not the largest collection of possible phrasings.

## Input

```json
[
  {
    "id": "analyze",
    "description": "Analyze datasets and extract insights.",
    "text": ["Analyze the dataset", "Examine the data"]
  },
  {
    "id": "export",
    "description": "Export data or results to a file.",
    "text": ["Export the results", "Save the output"]
  }
]
```

Each source row describes one Record: its unique `id`, its
`description` metadata and a nonempty `text` array. Each reference phrase
is vectorized independently and attached to the same Record ID. The
description is stored only once, not repeated for each reference. Additional
JSON metadata fields can be stored through the Record metadata API.

Exporting an Embdex database includes every Collection's Records, metadata,
reference vectors and HNSW graphs in one `.bin`.

## Choose representative references

Start with a small set of natural expressions for each association. Choose
phrases for **distinct ways of expressing the same idea**, not for different
spellings, polite prefixes, verb inflections or near-duplicates. Prefer a
phrase that covers several plausible queries to several phrases that all cover
the same narrow wording. More references are not automatically better.

Curate each language independently. People do not necessarily express the
same intent through literal translations, and frequency, register and
ambiguity vary by language and audience. Prefer language-appropriate,
common formulations supported by real usage or representative samples;
do not assume that phrases are frequent solely because they sound natural.

Keep boundaries between IDs clear. Avoid vague phrases that retrieve
unrelated associations, or formulations that imply a different action.
The corpus describes candidate associations, not necessarily commands:
prose, names, file paths and other subject matter are ordinary text.
Do not encode application-specific parsing rules or exceptions in the
retrieval engine to compensate for weak reference selection.

## Scope each corpus

Use **discrete, focused corpora**: one corpus for a coherent set of
associations in a particular application, capability or context. If a
collection spans unrelated subjects, split it into independently compiled
indexes rather than enlarging one general corpus. Keep common associations
in an appropriately scoped shared index only where they really need to
be available.

An application chooses which corpus to search from its current context.
For example, VOIX gives each App its own corpus and may use narrower nested
indexes. Do not search all indexes indiscriminately for every input or
assume unrelated associations compete in the same retrieval space. When
context is uncertain, select or disambiguate the relevant scope before
interpreting candidates. Scores from different indexes are not necessarily
comparable or calibrated.

A focused corpus reduces competition between unrelated references, but
**smaller does not automatically mean faster**: query embedding and the
number of evaluated windows can still dominate the cost. Measure both
quality and latency in the actual scoped retrieval flow.

The playground's combined English and Spanish corpora deliberately mix
many capabilities to test interference and robustness. They are **stress
fixtures, not recommended production corpus layouts**. Benchmark the
realistic focused corpora separately, then use mixed-collection tests as an
additional diagnostic. Do not add references to unrelated collections just
to raise the playground's aggregate score.

## Measure the contribution of each phrase

Maintain a **held-out** evaluation set with expected record IDs. If your
application performs text segmentation, evaluate span order and boundaries
separately from Embdex's vector search.
Do not copy its queries into the corpus merely to raise benchmark scores.
Include paraphrases, negative examples, contrasting associations and
ambiguous expressions. For applications that select multiple text spans,
include long and compound inputs in their own evaluations.

Use the same model and search settings when comparing two corpora. Compare
Top-1 accuracy, candidate recall, per-category accuracy, and median and
P95 latency. Unthresholded similarity search always returns its nearest
neighbors, so rejection of unrelated queries is an application-level test,
not an Embdex retrieval test.

Curate iteratively, in both directions:

1. Establish and retain a baseline with the existing compiled corpus.
2. Add or replace **one motivated reference at a time** when an important
    expression is missing. Avoid fixed quotas of phrases per ID.
3. Recompile the corpus, rerun the unchanged evaluation set and inspect
    both improvements and regressions, especially cross-ID confusion and
    long or compound inputs.
4. Perform **ablation**: remove one existing reference and compare against
    the baseline. Keep the smaller corpus when the phrase adds no distinct
    retrieval value or its costs outweigh its benefits.
5. Preserve only changes with a defensible measured benefit; otherwise
    revert them. Record the trade-off rather than reporting only an aggregate
    accuracy increase.

Adding a reference can change nearest-neighbor rankings for other IDs.
Measure both improvements and regressions in the intended collection.

The browser playground uses `bge-small-en-v1.5` through `libemb` as one
example embedding provider. Embdex itself accepts vectors from any provider.
Compare languages separately, using the model selected by your application.

## Prepare and publish

Generate reference vectors with your application's chosen embedding provider,
then create an Embdex collection and store each reference with its ID and
precomputed vector. The CLI accepts comma-separated numeric coordinates:

```sh
embdex new corpus.bin
embdex new corpus.bin --collection references --dimension 2
embdex set corpus.bin --collection references --id analyze \
  --reference "Analyze the dataset" --vector 0.6,0.8
```

The two-dimensional values are illustrative. Production vector dimensions and
coordinates must match the embedding model used for queries. The resulting
binary stores references, vectors and indexes, so applications can load it
without regenerating reference vectors.

The browser playground distributes prebuilt databases alongside its JSON
source corpora. Its `demo/pack-databases.mjs` script can repack **existing**
prepared vectors, but cannot generate vectors for new references. Generate
those vectors externally before adding references. When source data changes,
keep the matching published `.bin` synchronized, rerun the relevant benchmark
and refresh the browser cache.
