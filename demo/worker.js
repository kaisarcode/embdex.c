/**
 * worker.js - Embdex browser benchmark engine.
 * Summary: Builds vector collections from text datasets and evaluates retrieval.
 *
 * Author:  KaisarCode
 * Website: https://kaisarcode.com
 * License: https://www.gnu.org/licenses/lgpl-3.0.html
 */

import {collections, collectionForId, casesForCollection} from "./collections.mjs";

let db;
let embedder;
const queryVectors = new Map();
const QUERY_VECTOR_CACHE_LIMIT = 256;
let engine;
let language = "";
let dataset = [];
let cases = [];
let collection = "";
let activeRun = null;
let referenceCount = 0;
let knownIds = new Set();

/**
 * Return benchmark cases for the active collection.
 * @return {Array<object>} Cases in the active collection.
 */
const casesInCollection = () => casesForCollection(cases, collection.split("-").at(-1));

/**
 * Partition a legacy single-collection snapshot into separate collections.
 * Reuse persisted reference vectors, rather than generating embeddings.
 * Every target collection builds its own ANN graph.
 * @return {object} Partitioned database.
 */
function partitionDatabase(source, code, records) {
    const legacy = "references-" + code;
    const available = source.collections();
    if (!available.includes(legacy)) return source;
    const target = engine.database();
    try {
        const model = "bge-small-en-v1.5";
        const dimension = source.dimension(legacy);
        const metric = source.metric(legacy);
        for (const collectionName of Object.keys(collections))
            target.collection("references-" + code + "-" + collectionName,
                {model, dimension, metric});
        for (const row of records) {
            const collectionName = collectionForId(row.id);
            if (!collectionName) throw new Error("No collection for record: " + row.id);
            const records = source.get(legacy, row.id);
            for (const reference of row.text) {
                const record = records.find(entry =>
                    entry.reference === reference);
                if (!record)
                    throw new Error("Missing prepared reference: " +
                        row.id + ": " + reference);
                target.set("references-" + code + "-" + collectionName,
                    record.id, record.reference, record.vector);
            }
        }
        source.close();
        return target;
    } catch (error) {
        target.close();
        throw error;
    }
}

/**
 * Open the two independent published WebAssembly APIs.
 * @return {Promise<void>} Initialized database and embedding interfaces.
 */
async function initialize() {
    if (!engine) engine = (await import("./runtime/libembdex.js")).embdex;
    if (!embedder) embedder = (await import("./runtime/libemb.js")).emb;
}

/**
 * Vectorize a query using the model chosen by the playground.
 * Embdex receives only vectors. This bounded, model-specific cache belongs
 * to the consumer, not to the vector database.
 * @param {string} text Raw query.
 * @return {Float32Array} Query vector.
 */
function queryVector(text) {
    const cached = queryVectors.get(text);
    if (cached) {
        queryVectors.delete(text);
        queryVectors.set(text, cached);
        return cached;
    }
    const vector = embedder.embed(text);
    queryVectors.set(text, vector);
    if (queryVectors.size > QUERY_VECTOR_CACHE_LIMIT)
        queryVectors.delete(queryVectors.keys().next().value);
    return vector;
}

/**
 * Report progress during dataset indexing or benchmark execution.
 * @param {number} id Request identifier.
 * @param {number} done Completed items.
 * @param {number} total Total items.
 * @param {string} stage Active operation.
 * @return {void} Nothing.
 */
function progress(id, done, total, stage) {
    self.postMessage({id, progress: {done, total, stage}});
}

/**
 * Load one shipped language dataset and its held-out evaluation cases.
 * @param {string} code Selected dataset language.
 * @return {Promise<object>} Validated source and benchmark metadata.
 */
async function loadSource(code) {
    if (!["en", "es"].includes(code)) throw new Error("Unknown dataset.");
    const [a, b] = await Promise.all([
        fetch("./corpora/" + code + ".json"),
        fetch("./benchmarks/" + code + ".json")
    ]);
    if (!a.ok || !b.ok) throw new Error("Dataset or benchmark cases unavailable.");
    const records = await a.json();
    const tests = await b.json();
    return validate(records, tests, code);
}

/**
 * Validate records before mutating a database.
 * @param {unknown} records Dataset source records.
 * @param {unknown} tests Evaluation cases.
 * @param {string} name Dataset identifier.
 * @return {object} Normalized dataset descriptor.
 */
function validate(records, tests, name) {
    if (!Array.isArray(records) || !records.length ||
        !records.every(row => row && typeof row.id === "string" &&
            row.id.trim() && typeof row.description === "string" &&
            row.description.trim() && Array.isArray(row.text) && row.text.length &&
            row.text.every(value => typeof value === "string" && value.trim())))
        throw new Error("Dataset requires records with id and text arrays.");
    if (!Array.isArray(tests) ||
        !tests.every(row => typeof row.query === "string" &&
            Array.isArray(row.expected) &&
            row.expected.every(id => typeof id === "string")))
        throw new Error("Invalid benchmark fixture.");
    return {records, tests, name};
}

/**
 * Open a prepared example database without regenerating its vectors or index.
 * @param {object} source Example descriptions and benchmark cases.
 * @param {number} request Worker request ID.
 * @return {Promise<object>} Database summary.
 */
async function openPrepared(source, request) {
    progress(request, 0, 1, "Loading prepared database");
    const start = performance.now();
    const response = await fetch("./databases/" + source.name + ".bin");
    if (!response.ok)
        throw new Error("Prepared " + source.name + " database unavailable.");
    const bytes = new Uint8Array(await response.arrayBuffer());
    await initialize();
    const opened = engine.database(bytes);
    const next = partitionDatabase(opened, source.name, source.records);
    const name = "references-" + source.name + "-data";
    if (!next.collections().includes(name) ||
        next.dimension(name) !== embedder.dimension()) {
        next.close();
        throw new Error("Prepared database is incompatible with the example data.");
    }
    if (db) db.close();
    queryVectors.clear();
    db = next;
    collection = name;
    language = source.name;
    dataset = source.records;
    knownIds = new Set(dataset.filter(row =>
        collectionForId(row.id) === "data").map(row => row.id));
    cases = source.tests;
    referenceCount = dataset.reduce((n, row) => n + row.text.length, 0);
    progress(request, 1, 1, "Ready");
    return {language, collection, collections: db.collections(),
        records: knownIds.size,
        references: dataset.filter(row => collectionForId(row.id) === "data")
            .reduce((n, row) => n + row.text.length, 0),
        cases: casesInCollection().length,
        dimension: db.dimension(collection), ms: performance.now() - start,
        bytes: bytes.length,
        prepared: true};
}

/**
 * Search a collection using a locally generated query embedding.
 * @param {string} text Natural-language query.
 * @param {number} limit Maximum results.
 * @return {object} Ranked records and measured timings.
 */
function search(text, limit) {
    if (!db) throw new Error("Load a dataset first.");
    if (typeof text !== "string" || !text.trim())
        throw new Error("Enter a query.");
    if (!Number.isInteger(limit) || limit < 1 || limit > 50)
        throw new Error("Invalid result limit.");
    const start = performance.now();
    const vector = queryVector(text);
    const embeddedMs = performance.now() - start;
    const then = performance.now();
    let depth = limit;
    let records = [];
    let unique;

    do {
        records = db.search(collection, vector, {limit: depth});
        unique = new Map();
        for (const record of records)
            if (!unique.has(record.id)) unique.set(record.id, record);
        if (unique.size >= limit || records.length < depth) break;
        if (depth >= 2147483647) break;
        depth = Math.min(2147483647, depth * 2);
    } while (true);
    const ranked = [...unique.values()].slice(0, limit).map(row => ({
        id: row.id,
        description: db.meta(collection, row.id)?.description ?? "",
        score: row.score
    }));
    return {records: ranked, embeddedMs, searchMs: performance.now() - then,
        totalMs: performance.now() - start};
}

/**
 * Compute the median duration from completed samples.
 * @param {number[]} numbers Durations in milliseconds.
 * @return {number} Median milliseconds.
 */
function median(numbers) {
    if (!numbers.length) return 0;
    const sorted = [...numbers].sort((a, b) => a - b);
    const mid = Math.floor(sorted.length / 2);
    return sorted.length % 2 ? sorted[mid] :
        (sorted[mid - 1] + sorted[mid]) / 2;
}

/**
 * Return the nearest-rank 95th-percentile observation.
 * @param {number[]} numbers Duration samples.
 * @return {number} P95 milliseconds.
 */
function p95(numbers) {
    if (!numbers.length) return 0;
    const sorted = [...numbers].sort((a, b) => a - b);
    return sorted[Math.ceil(sorted.length * .95) - 1];
}

/**
 * Evaluate the shipped held-out cases without altering their expected IDs.
 * @param {number} id Request identifier.
 * @param {object} options Search options.
 * @param {number} limit Maximum cases from the fixture.
 * @return {Promise<object>} Case and aggregate results.
 */
async function benchmark(id, limit, repeats) {
    if (!db) throw new Error("Load a dataset first.");
    if (!Number.isInteger(limit) || limit < 1)
        throw new Error("Invalid case count.");
    if (![1, 3, 5].includes(repeats))
        throw new Error("Invalid benchmark repeat count.");
    if (activeRun) throw new Error("A benchmark is already running.");
    const selected = casesInCollection().filter(item =>
        item.expected.length > 0).slice(0, limit);
    const run = {id, stopped: false};
    const rows = [];
    const durations = [];
    const firstPassDurations = [];
    const repeatedDurations = [];
    const original = db;
    const benchmarkDb = engine.database(db.export());
    db = benchmarkDb;
    activeRun = run;
    try {
        for (const item of selected) {
            if (run.stopped) break;
            const samples = [];
            let result;
            for (let repeat = 0; repeat < repeats; repeat++) {
                result = search(item.query, 5);
                samples.push(result.totalMs);
                durations.push(result.totalMs);
                if (repeat === 0) firstPassDurations.push(result.totalMs);
                else repeatedDurations.push(result.totalMs);
            }
            const predicted = [...new Set(result.records.map(row => row.id))];
            const recall = item.expected.every(expected =>
                predicted.includes(expected));
            const top1 = result.records[0]?.id === item.expected[0];
            rows.push({
                id: item.id, category: item.category, query: item.query,
                expected: item.expected, predicted,
                exact: recall, recall, top1,
                latencyMs: median(samples),
                evaluated: 1, truncated: false
            });
            progress(id, rows.length, selected.length, "Benchmark");
            await new Promise(resolve => setTimeout(resolve, 0));
        }
    } finally {
        db = original;
        benchmarkDb.close();
        activeRun = null;
    }
    const times = durations;
    const positive = rows;
    return {
        language, collection, repeats, total: selected.length, completed: rows.length,
        stopped: run.stopped, rows,
        metrics: {
            top1: rows.length ? rows.filter(row => row.top1).length / rows.length : null,
            positiveTop1: positive.length ?
                positive.filter(row => row.exact).length / positive.length : null,
            positives: positive.length,
            negatives: 0,
            recall: positive.length ? positive.filter(row => row.recall).length / positive.length : null,
            rejection: null,
            medianMs: median(times), p95Ms: p95(times),
            firstPassMedianMs: median(firstPassDurations),
            repeatedMedianMs: repeatedDurations.length ?
                median(repeatedDurations) : null,
            positiveMedianMs: positive.length ?
                median(positive.map(row => row.latencyMs)) : null,
            negativeMedianMs: null,
            evaluated: rows.length ? rows.reduce((sum, row) =>
                sum + row.evaluated, 0) / rows.length : 0,
            truncated: rows.filter(row => row.truncated).length,
            byCategory: Object.fromEntries([...new Set(
                rows.map(row => row.category))].map(category => {
                const sample = rows.filter(row => row.category === category);
                return [category, {total: sample.length,
                    exact: sample.filter(row => row.exact).length,
                    recall: sample.filter(row => row.recall).length}];
            }))
        }
    };
}

/**
 * Insert a reference and measure embedding and database mutation separately.
 * @param {object} payload Logical ID and source text.
 * @return {object} Updated ID, action and timing measurements.
 */
function set(payload) {
    if (!db) throw new Error("Load a dataset first.");
    if (!payload.id?.trim() || !payload.reference?.trim())
        throw new Error("Enter a record ID and reference.");
    const existing = db.get(collection, payload.id);
    const found = existing.some(row => row.reference === payload.reference);
    const start = performance.now();
    const coordinates = embedder.embed(payload.reference);
    const embedMs = performance.now() - start;
    if (typeof payload.description !== "string" ||
        !payload.description.trim())
        throw new Error("Enter the Record description.");
    const writeStart = performance.now();
    const staged = engine.database(db.export());
    try {
        staged.set(collection, payload.id, payload.reference, coordinates);
        staged.meta(collection, payload.id,
            {description: payload.description.trim()});
    } catch (error) {
        staged.close();
        throw error;
    }
    const original = db;
    db = staged;
    original.close();
    knownIds.add(payload.id);
    const writeMs = performance.now() - writeStart;
    const records = db.get(collection, payload.id).map(({id, reference}) =>
        ({id, reference}));
    return {records, action: found ? "Updated existing reference" :
        existing.length ? "Added reference to existing ID" : "Added new ID",
        embedMs, writeMs, totalMs: performance.now() - start};
}

/**
 * Replace one logical record by removing its old references and adding
 * a new one.
 * @param {object} payload Logical ID and replacement text.
 * @return {object} New record state and elapsed timings.
 */
function replace(payload) {
    if (!db) throw new Error("Load a dataset first.");
    if (!payload.id?.trim() || !payload.reference?.trim())
        throw new Error("Enter a record ID and replacement text.");
    const previous = db.get(collection, payload.id);
    if (!previous.length) throw new Error("ID not found: " + payload.id);
    if (typeof payload.description !== "string" ||
        !payload.description.trim())
        throw new Error("Enter the Record description.");
    const start = performance.now();
    const coordinates = embedder.embed(payload.reference);
    const embedMs = performance.now() - start;
    const writeStart = performance.now();
    const staged = engine.database(db.export());
    try {
        staged.del(collection, payload.id);
        staged.set(collection, payload.id, payload.reference, coordinates);
        staged.meta(collection, payload.id,
            {description: payload.description.trim()});
    } catch (error) {
        staged.close();
        throw error;
    }
    const previousDatabase = db;
    db = staged;
    previousDatabase.close();
    const writeMs = performance.now() - writeStart;
    return {records: db.get(collection, payload.id).map(({id, reference}) =>
        ({id, reference})), action: "Replaced all references for " + payload.id,
        embedMs, writeMs, totalMs: performance.now() - start};
}

/**
 * Retrieve all references belonging to a logical record ID.
 * @param {string} id Record ID.
 * @return {object} Matching references and elapsed lookup time.
 */
function get(id) {
    if (!db) throw new Error("Load a dataset first.");
    if (!id?.trim()) throw new Error("Enter a record ID.");
    const start = performance.now();
    const records = db.get(collection, id);
    const description = db.meta(collection, id)?.description ?? "";
    return {description,
        records: records.map(({id, reference}) => ({id, reference})),
        totalMs: performance.now() - start};
}

/**
 * Delete an ID and all its references, measuring the database operation.
 * @param {string} id Record ID.
 * @return {object} Deleted ID and elapsed time.
 */
function remove(id) {
    if (!db) throw new Error("Load a dataset first.");
    if (!id?.trim()) throw new Error("Enter a record ID.");
    const start = performance.now();
    db.del(collection, id);
    knownIds.delete(id);
    return {deleted: id, totalMs: performance.now() - start};
}

/**
 * Dispatch an operation from the page.
 * @param {number} id Worker request ID.
 * @param {string} type Operation identifier.
 * @param {object} payload Operation data.
 * @return {Promise<unknown>} Operation result.
 */
async function dispatch(id, type, payload) {
    if (type === "load") return openPrepared(await loadSource(payload.language), id);
    if (type === "collection") {
        if (!db || !db.collections().includes(payload.collection))
            throw new Error("Unknown collection.");
        collection = payload.collection;
        knownIds = new Set(dataset.filter(row =>
            collectionForId(row.id) === collection.split("-").at(-1))
            .map(row => row.id));
        return {collection, records: knownIds.size,
            references: [...knownIds].reduce((n, id) =>
                n + db.get(collection, id).length, 0),
            cases: casesInCollection().length,
            dimension: db.dimension(collection)};
    }
    if (type === "search") return search(payload.query, payload.limit);
    if (type === "benchmark") return benchmark(id, payload.limit, payload.repeats);
    if (type === "set") return set(payload);
    if (type === "replace") return replace(payload);
    if (type === "list") {
        if (!db) throw new Error("No database is loaded.");

        /**
         * Select a record's serializable fields.
         * @return {object} Record identifier and reference.
         */
        return [...knownIds].flatMap(id => {
            const description = db.meta(collection, id)?.description ?? "";
            return db.get(collection, id).map(({id, reference}) =>
                ({id, reference, description}));
        });
    }
    if (type === "get") return get(payload.id);
    if (type === "delete") return remove(payload.id);
    if (type === "export") {
        if (!db) throw new Error("Load a dataset first.");
        const bytes = db.export();
        return {bytes: bytes.buffer, size: bytes.byteLength};
    }
    if (type === "import") {
        await initialize();
        const next = engine.database(new Uint8Array(payload.bytes));
        const available = next.collections();
        if (!available.length) {
            next.close();
            throw new Error("This database has no text collections to search.");
        }
        const name = available[0];
        if (db) db.close();
        queryVectors.clear();
        db = next;
        collection = name;
        language = "imported";
        dataset = [];
        knownIds = new Set();
        cases = [];
        referenceCount = 0;
        return {collection, collections: available,
            dimension: db.dimension(collection)};
    }
    throw new Error("Unknown operation.");
}

/**
 * Handle requests and benchmark cancellation on the Web Worker thread.
 * @param {MessageEvent} event Requested action.
 * @return {Promise<void>} Nothing.
 */
self.onmessage = async event => {
    const {id, type, payload = {}} = event.data;
    if (type === "stop") {
        if (activeRun?.id === payload.id) activeRun.stopped = true;
        return;
    }
    try {
        self.postMessage({id, result: await dispatch(id, type, payload)});
    } catch (error) {
        self.postMessage({id, error: error?.message || String(error)});
    }
};
