/**
 * WebAssembly vector database contract tests.
 * Embdex must not generate embeddings or require libemb.
 */
import assert from "node:assert/strict";
import {readFileSync} from "node:fs";
import {spawnSync} from "node:child_process";
import {fileURLToPath} from "node:url";
import {embdex} from "../bin/wasm/wasm32/libembdex.js";


/**
 * Run the C WebAssembly cases and retain the results.
 * @return Reported C cases.
 */
function nativeCases() {
    const directory = fileURLToPath(new URL("../.build/test-wasm/", import.meta.url));
    const native = spawnSync(process.execPath, ["embdex-test.js", "all"], {
        cwd: directory, encoding: "utf8"
    });
    const entries = [];
    let summary = null;

    if (native.error) throw native.error;
    if (native.status !== 0) {
        process.stdout.write(native.stdout || "");
        process.stderr.write(native.stderr || "");
        throw new Error("C WebAssembly contract tests failed");
    }
    for (const line of (native.stdout || "").trim().split(/\r?\n/)) {
        const match = /^\[(\d+)\/(\d+)\] \[(PASS|FAIL)\] ([^:]+): (.+)$/.exec(line);

        if (match) {
            if (Number(match[1]) !== entries.length + 1)
                throw new Error("Invalid C case index: " + line);
            entries.push({
                name: match[4], detail: match[5],
                passed: match[3] === "PASS", total: Number(match[2])
            });
        } else {
            const count = /^(\d+) passed, (\d+) failed$/.exec(line);

            if (!count) throw new Error("Unexpected C test output: " + line);
            summary = [Number(count[1]), Number(count[2])];
        }
    }
    const failures = entries.filter(item => !item.passed).length;

    if (entries.length === 0 || summary === null ||
        summary[0] !== entries.length - failures ||
        summary[1] !== failures ||
        entries.some(item => item.total !== entries.length))
        throw new Error("Invalid C test summary");
    return entries;
}

/**
 * Validate the JavaScript projection.
 * @return None.
 */
function javascriptCase() {
    assert.equal(embdex.version(), JSON.parse(readFileSync(
        new URL("../manifest.json", import.meta.url), "utf8")).version);
    assert.equal(typeof embdex.build, "undefined");
    assert.equal(typeof embdex.open, "undefined");
    const db = embdex.database();
    try {
        db.collection("data", {dimension: 3});
        db.collection("other", {model: "another-model", dimension: 3});
        assert.equal(typeof db.searchText, "undefined");
        assert.deepEqual(db.collections(), ["data", "other"]);
        db.set("data", "one", "first", new Float32Array([1, 0, 0]));
        db.set("data", "two", "second", new Float32Array([0, 1, 0]));
        db.set("other", "three", "third", new Float32Array([1, 0, 0]));
        db.meta("data", "one", {description: "First record", tag: 7});
        db.meta("other", "three", {description: "Independent collection"});
        assert.deepEqual(db.meta("data", "one"),
            {description: "First record", tag: 7});
        assert.equal(db.meta("data", "three"), null);
        assert.deepEqual(db.search("data", new Float32Array([1, 0, 0]),
            {limit: 2}).map(item => item.id).sort(), ["one", "two"]);
        assert.deepEqual(db.search("other", new Float32Array([1, 0, 0]),
            {limit: 2}).map(item => item.id), ["three"]);
        assert.throws(() => db.search("data", new Float32Array(2)));
        db.set("data", "three", "third", new Float32Array([1, 0, 0]));
        db.meta("data", "three", {category: "control", rank: 2});
        const page = db.records("data", {limit: 1, offset: 1});
        assert.equal(page.total, 3);
        assert.deepEqual(page.records.map(row => row.id), ["three"]);
        assert.equal(page.records[0].references, 1);
        assert.deepEqual(page.records[0].metadata,
            {category: "control", rank: 2});
        const withoutMetadata = db.records("data");
        assert.deepEqual(withoutMetadata.records.map(row => row.id),
            ["one", "three", "two"]);
        assert.equal(withoutMetadata.records[2].metadata, null);
        const filtered = db.records("data", {
            filter: {category: "control"}, limit: 20
        });
        assert.deepEqual(filtered.records.map(row => row.id), ["three"]);
        assert.equal(filtered.total, 1);
        assert.deepEqual(db.search("data", new Float32Array([1, 0, 0]), {
            limit: 5, filter: {category: "control"}
        }).map(row => row.id), ["three"]);
        assert.throws(() => db.records("data", {offset: -1}));
        assert.throws(() => db.records("data", {filter: "invalid"}));
        const copy = embdex.database(db.export());
        try {
            assert.deepEqual(copy.get("other", "three")
                .map(item => item.reference), ["third"]);
            assert.deepEqual(copy.meta("data", "one"),
                {description: "First record", tag: 7});
            copy.meta("data", "one", null);
            assert.equal(copy.meta("data", "one"), null);
            const remaining = copy.records("data");
            assert.equal(remaining.total, 3);
            assert.equal(remaining.records.find(row =>
                row.id === "two").metadata, null);
            assert.deepEqual(copy.get("data", "one")
                .map(item => item.reference), ["first"]);
            copy.del("other", "three");
            assert.equal(copy.meta("other", "three"), null);
        } finally { copy.close(); }
    } finally { db.close(); }
}

/**
 * Print one numbered C and JavaScript test report.
 * @return None.
 */
function main() {
    const entries = nativeCases();
    let passed = true;

    try { javascriptCase(); }
    catch (error) {
        passed = false;
        console.error("JavaScript case failed:", error);
    }
    entries.push({
        name: "js_api",
        detail: "JavaScript vector-only API without model dependency",
        passed
    });
    const total = entries.length;
    const failures = entries.filter(item => !item.passed).length;

    for (const [i, item] of entries.entries())
        console.log(`[${i + 1}/${total}] [${item.passed ? "PASS" : "FAIL"}] ${item.name}: ${item.detail}`);
    console.log(`${total - failures} passed, ${failures} failed`);
    if (failures) process.exitCode = 1;
}

main();
