# Text matching in applications

Embdex itself searches vectors. It does not tokenize text, select text
windows, generate embeddings, or decide which matches to accept.

An application that needs to find multiple associations in one input can:

1. Split input into candidate spans using its own segmentation algorithm.
2. Generate or reuse each span's vector using its chosen embedding provider.
3. Retrieve the nearest references with `db.search(collection, vector)`.
4. Apply application-specific thresholds, overlap rules and presentation.

Applications may choose different embedding models, segmentation algorithms,
acceptance rules, or no text matching at all. These operations are independent
of Embdex's vector search API.

See [Public API](../api.md) and [Preparing corpora](../data-preparation.md).
