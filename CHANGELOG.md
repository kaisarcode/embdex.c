# Changelog

## Version 1.1.0

Harden native file persistence and consolidate distribution.

- Serialize native commits and reject stale file-backed handles.
- Create exclusive temporary snapshots and preserve neighboring files.
- Reject unsafe native file types and synchronize compacted snapshots.
- Keep database creation idempotent instead of clearing an existing file.
- Extend persistence tests and package portable target builds.

## Version 1.0.0

Initial tagged release of the model-independent vector database with
collections, mutable records, metadata, similarity search, and a portable
snapshot format with native single-file journaling.
