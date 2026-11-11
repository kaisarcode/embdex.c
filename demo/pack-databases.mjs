/**
 * Prepare the demo's self-contained multi-collection snapshots from the
 * legacy combined example snapshots, without generating any embeddings.
 *
 * Run after publishing matching WASM artifacts to demo/runtime.
 */
import {readFile, rename, writeFile} from "node:fs/promises";
import {fileURLToPath} from "node:url";
import {join, dirname} from "node:path";
import {embdex} from "./runtime/libembdex.js";
import {collections, collectionForId} from "./collections.mjs";

const root = dirname(fileURLToPath(import.meta.url));

for (const language of ["en", "es"]) {
    const path = join(root, "databases", language + ".bin");
    const sourcePath = join(root, "corpora", language + ".json");
    const source = JSON.parse(await readFile(sourcePath, "utf8"));
    const bytes = await readFile(path);
    const opened = embdex.database(new Uint8Array(bytes));
    const legacy = "references-" + language;
    try {
        const fromLegacy = opened.collections().includes(legacy);
        const expected = Object.keys(collections).map(
            collectionName => legacy + "-" + collectionName);
        if (!fromLegacy &&
            !expected.every(name => opened.collections().includes(name)))
            throw new Error(language + ": unsupported database collections");
        const target = embdex.database();
        try {
            const sourceCollection = fromLegacy ? legacy : expected[0];
            const dimension = opened.dimension(sourceCollection);
            const metric = opened.metric(sourceCollection);
            for (const collectionName of Object.keys(collections))
                target.collection(legacy + "-" + collectionName, {
                    model: "bge-small-en-v1.5", dimension, metric
                });
            let copied = 0;
            for (const row of source) {
                const collectionName = collectionForId(row.id);
                if (!collectionName)
                    throw new Error("Missing collection for " + row.id);
                const sourceCollection = fromLegacy ? legacy :
                    legacy + "-" + collectionName;
                const records = opened.get(sourceCollection, row.id);
                if (typeof row.description !== "string" ||
                    !row.description.trim())
                    throw new Error("Missing description for " + row.id);
                target.meta(legacy + "-" + collectionName, row.id,
                    {description: row.description});
                for (const reference of row.text) {
                    const record = records.find(entry =>
                        entry.reference === reference);
                    if (!record)
                        throw new Error("Missing stored vector for " +
                            row.id + ": " + reference);
                    target.set(legacy + "-" + collectionName, record.id,
                        record.reference, record.vector);
                    copied++;
                }
            }
            const packed = target.export();
            const verified = embdex.database(packed);
            try {
                for (const collectionName of Object.keys(collections)) {
                    const name = legacy + "-" + collectionName;
                    if (!verified.collections().includes(name))
                        throw new Error("Missing packed collection " + name);
                    for (const row of source.filter(item =>
                        collectionForId(item.id) === collectionName)) {
                        const meta = verified.meta(name, row.id);
                        if (meta?.description !== row.description)
                            throw new Error("Missing packed metadata: " + row.id);
                    }
                }
            } finally {
                verified.close();
            }
            const temp = path + ".tmp";
            await writeFile(temp, packed);
            await rename(temp, path);
            console.log(language + ": packed " + copied +
                " existing vectors into " + Object.keys(collections).length +
                " collections");
        } finally {
            target.close();
        }
    } finally {
        opened.close();
    }
}
