# Embdex database format

The mutable Embdex database is self-contained. One binary value describes its
Collections, their Records, metadata and ANN topology. The native file adds a private
journal so ordinary commits append changed serialized regions instead of
rewriting the entire database.

## Binary snapshot

All integers use little-endian representation and numeric vectors use IEEE
754 binary32. Names and references are byte-preserving UTF-8 strings with
explicit lengths. The format contains no process pointers, host-dependent
structures, separate index files or externally stored model binaries.

The snapshot begins with a 16-byte header:

| Field | Bytes | Meaning |
| --- | --- | --- |
| Magic | 8 | `EMBDEXDB` |
| Format | 4 | Version 1 |
| Collections | 4 | Number of independent collections |

Each collection has a 40-byte descriptor, followed by its name, model identifier,
serialized key-value collection and serialized HNSW graph.

| Field | Bytes | Meaning |
| --- | --- | --- |
| Name length | 4 | UTF-8 collection name length |
| Model length | 4 | Model identifier length |
| Dimension | 8 | Vector coordinates per reference |
| Metric | 4 | Distance metric identifier |
| Sequence | 8 | Next stable internal vector identifier counter |
| Records length | 8 | Serialized record collection size |
| Graph length | 4 | Serialized ANN state size |

Within each Collection, the key-value snapshot stores two kinds of entries:
internal numeric vector identifiers for reference phrases and vectors, and
`m:<record-id>` entries for Record metadata. Metadata is stored once per
logical Record ID as a NUL-terminated JSON document, independently of how
many references that Record owns. These entries are not inserted into the
HNSW graph.

The graph maps internal numeric vector identifiers to ANN entries. Its
serialized topology is preserved and restored without rebuilding on open.
Metadata entries are excluded from the reference/graph count consistency check.
Deleting a Record also deletes its metadata. A trailing eight-byte FNV-1a
checksum detects accidental snapshot corruption.

`kc_embdex_db_export()` returns an in-memory snapshot owned by the database
until the next export or close. `kc_embdex_db_open()` copies and validates
the complete snapshot, including the underlying collection and ANN graph.

## Native single-file journal

`kc_embdex_db_open_file()` and `kc_embdex_db_save()` operate on one
database filename. The file begins with a 32-byte base header containing
the magic `EMBDXF01`, format version, initial snapshot size and checksum,
followed by its complete serialized database snapshot.

Subsequent commits append a frame containing:

1. A header with magic `EMBDXD01`, previous snapshot checksum, new logical
    size, patch count and encoded patch byte length.
2. Changed 4 KiB logical pages, each identified by a 64-bit offset and a
    32-bit byte length.
3. The checksum of the newly reconstructed snapshot, the `EMBCOMIT` marker
    and an integrity checksum covering the entire commit.

The reader starts with the base and replays only complete, checksummed
frames. An incomplete trailing frame is ignored, leaving the preceding
committed snapshot usable. A malformed complete frame is rejected instead
of silently making corrupted records available. New writes first discard
an incomplete suffix and then append a new commit.

When historical frames make the physical file significantly larger than its
live snapshot, Embdex compacts into a new base using an exclusive
temporary file in the same directory and a rename. An uncommitted
temporary file may remain after an interrupted compaction and can be
discarded after recovery. It is not part of the committed database.

## Consistency and ownership

An in-memory mutation prepares copies of the relevant record collection and
its ANN topology. It publishes the pair only after both operations succeed.
Failures do not publish half a record/index update. An unchanged reference
vector does not trigger a graph replacement.

The persistence protocol is separate from the in-memory publication
contract. Native commits flush file buffers and request filesystem
synchronization before reporting success. Compaction also synchronizes
the parent directory on native POSIX targets or uses a write-through
replacement on Windows. Actual power-loss guarantees depend on the
platform and filesystem.

Native commits are serialized by an operating-system lock on an empty
sibling `FILE.embdex.lock`. The lock contains no database data and must
not be deleted while any process may be using the file. File-backed
handles remember the state they opened or last saved. A conflicting
commit returns `KC_EMBDEX_ECONFLICT` rather than overwriting a newer
snapshot. Reopen the database before retrying a conflicting operation.

Readers that reopen a file recover the last complete verified state;
already-open handles retain their own snapshots. A new database can be
saved to a new path; saving an unbound in-memory snapshot is an explicit
replacement of the destination. Native database files must be ordinary
files without symbolic or multiple hard links. Use a trusted parent
directory. An I/O error can leave the outcome uncertain; reopen and
verify before retrying.
Corrupted complete frames are rejected. The checksum detects accidental
corruption and is not a cryptographic authenticity mechanism.

The committed database requires no external files. Browser/WASM applications
use portable in-memory snapshot bytes; saving them to IndexedDB or other
browser storage is the application's explicit persistence choice.
Hosts must serialize independent WebAssembly instances sharing storage.

## Limits and performance

The journal writes changed 4 KiB regions of the serialized snapshot. A mutation
serializes the relevant in-memory graph and collection to create an atomic
staged state. Large shifts in serialized layouts can cause many pages to differ.

Each Collection has one ANN graph.
