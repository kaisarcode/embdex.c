/**
 * Validate demo corpus partitioning and independent benchmark fixtures.
 * Requires only Node.js; does not load the embedding model.
 */
import assert from "node:assert/strict";
import {readFile} from "node:fs/promises";
import {dirname, join} from "node:path";
import {fileURLToPath} from "node:url";
import {collections, collectionForId, casesForCollection} from "./collections.mjs";

const root = dirname(fileURLToPath(import.meta.url));
for (const language of ["en", "es"]) {
    const records = JSON.parse(await readFile(
        join(root, "corpora", language + ".json"), "utf8"));
    const cases = JSON.parse(await readFile(
        join(root, "benchmarks", language + ".json"), "utf8"));
    const ids = new Set(records.map(row => row.id));
    assert.equal(ids.size, records.length, "Duplicate record ID");
    assert.equal(ids.size, Object.values(collections)
        .reduce((sum, names) => sum + names.length, 0),
        "Every configured ID must have exactly one record");
    for (const row of records) {
        assert.ok(collectionForId(row.id),
            "Unmapped record: " + row.id);
        assert.equal(row.text.length, new Set(row.text).size,
            "Duplicate references: " + row.id);
        assert.ok(row.text.length > 0);
        assert.equal(typeof row.description, "string");
        assert.ok(row.description.trim(), "Missing record description: " + row.id);
    }
    for (const item of cases) {
        assert.ok(item.expected.length <= 1,
            "Compound queries belong to application-level tests: " + item.id);
        for (const id of item.expected)
            assert.ok(ids.has(id), "Unknown expected ID: " + id);
    }
    for (const [collection, names] of Object.entries(collections)) {
        for (const id of names)
            assert.ok(ids.has(id), "Unmapped collection ID: " + id);
        const selected = casesForCollection(cases, collection);
        assert.ok(selected.length, "No benchmark cases for " + collection);
        assert.ok(selected.some(item => item.expected.length > 0),
            "No positive cases for " + collection);
        for (const item of selected)
            assert.ok(item.expected.length === 0 ||
                item.expected.every(id => names.includes(id)),
                "Cross-collection benchmark case: " + item.id);
        console.log(language + " / " + collection + ": " +
            names.length + " records, " + selected.length + " cases");
    }
}
console.log("All collection fixtures valid");
