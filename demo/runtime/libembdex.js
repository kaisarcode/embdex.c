/**
 * libembdex.js - WebAssembly JavaScript projection.
 * Summary: Build and search portable association maps from JavaScript.
 *
 * Author:  KaisarCode
 * Website: https://kaisarcode.com
 * License: https://www.gnu.org/licenses/lgpl-3.0.html
 */

import createModule from "./libembdex.mjs";

const wasm = await createModule();

/**
 * Allocates WebAssembly memory.
 * @param {number} size Allocation size in bytes.
 * @return {number} Allocated memory address.
 */
function allocate(size) {
    const ptr = wasm._malloc(Math.max(1, size));
    if (!ptr) throw new Error("Out of WebAssembly memory");
    return ptr;
}

/**
 * Stores a JavaScript string in WebAssembly memory.
 * @param {string} text String to store.
 * @return {number} Address of the stored string.
 */
function cstring(text) {
    if (typeof text !== "string") throw new TypeError("Expected a string");
    const size = wasm.lengthBytesUTF8(text) + 1;
    const ptr = allocate(size);
    wasm.stringToUTF8(text, ptr, size);
    return ptr;
}

/**
 * Reads a WebAssembly string.
 * @param {number} ptr Address of the string.
 * @return {?string} Decoded string or null.
 */
function string(ptr) { return ptr ? wasm.UTF8ToString(ptr) : null; }

/**
 * Reads an unsigned integer from WebAssembly memory.
 * @param {number} ptr Address of the integer.
 * @return {number} Unsigned integer value.
 */
function uint(ptr) { return wasm.getValue(ptr, "i32") >>> 0; }

/**
 * Raises an error for a native failure status.
 * @param {number} status Native status code.
 * @return {void} Nothing.
 */
function check(status) {
    if (status !== 0)
        throw new Error(string(wasm._kc_embdex_strerror(status)) ||
            "Native error " + status);
}

/** Model-independent vector database projection. */
export const embdex = {

    /**
     * Return the native Embdex library version.
     * @return {string} Semantic version.
     */
    version() { return wasm.UTF8ToString(wasm._kc_embdex_version()); }
};

/**
 * Open a mutable vector database with optional serialized state.
 * @param {Uint8Array} binary Optional complete database snapshot.
 * @return {object} Database operations with managed memory.
 */
embdex.database = function database(binary) {
    if (binary !== undefined && !(binary instanceof Uint8Array))
        throw new TypeError("Expected Uint8Array");
    const out = allocate(4);
    let input = 0, handle = 0;
    try {
        if (binary !== undefined) {
            input = allocate(binary.length);
            wasm.HEAPU8.set(binary, input);
        }
        check(wasm._kc_embdex_db_open(out, input,
            binary === undefined ? 0 : binary.length));
        handle = uint(out);
    } finally {
        if (input) wasm._free(input);
        wasm._free(out);
    }

    /**
     * Return the active database handle.
     * @return {number} Native database handle.
     */
    function valid() {
        if (!handle) throw new Error("Database is closed");
        return handle;
    }

    /**
     * Run an operation with a temporarily allocated native string.
     * @param {string} value Source string.
     * @param {function} action Callback receiving the pointer.
     * @return {*} Callback return value.
     */
    function withText(value, action) {
        if (!value || typeof value !== "string" || value.includes("\0"))
            throw new TypeError("Expected nonempty string");
        const ptr = cstring(value);
        try { return action(ptr); }
        finally { wasm._free(ptr); }
    }

    /**
     * Convert optional metadata equality conditions into JSON for the engine.
     * @param {object} filter Optional field/value equality conditions.
     * @param {function} action Receives native filter pointer or zero.
     * @return {*} Callback return value.
     */
    function withFilter(filter, action) {
        if (filter === undefined) return action(0);
        if (filter === null || typeof filter !== "object" ||
            Array.isArray(filter))
            throw new TypeError("Expected metadata filter object");
        return withText(JSON.stringify(filter), action);
    }

    /**
     * Project one stored C entry into independently owned JavaScript data.
     * @param {number} ptr Native record pointer.
     * @param {number} score Native similarity.
     * @return {object} Copied logical ID, reference, vector and score.
     */
    function entry(ptr, score) {
        const vector = uint(ptr + 8);
        const dimension = uint(ptr + 12);
        return {
            id: string(uint(ptr)),
            reference: string(uint(ptr + 4)),
            vector: wasm.HEAPF32.slice(vector / 4,
                vector / 4 + dimension),
            score
        };
    }

    /**
     * Receive borrowed native callback records as independent objects.
     * @param {function} invoke Native enumeration or search invocation.
     * @return {Array<object>} Copied results.
     */
    function collect(invoke) {
        const results = [];
        const callback = wasm.addFunction((ptr, score) => {
            results.push(entry(ptr, score));
            return 0;
        }, "iidi");
        try {
            check(invoke(callback));
            return results;
        } finally { wasm.removeFunction(callback); }
    }

    return {

        /**
         * Declare a semantic collection with its vector model and metric.
         * @param {string} name Collection name.
         * @param {object} options Dimension, model and optional metric.
         * @return {void} None.
         */
        collection(name, {dimension, metric = 1, model = "external"}) {
            if (!Number.isSafeInteger(dimension) || dimension < 1 ||
                !Number.isInteger(metric))
                throw new TypeError("Invalid collection parameters");
            return withText(name, n => withText(model, m =>
                check(wasm._kc_embdex_db_collection(valid(), n, m,
                    dimension, metric))));
        },

        /**
         * List the collections contained in this database.
         * @return {string[]} Collection names in database order.
         */
        collections() {
            const handle = valid();
            const count = wasm._kc_embdex_db_collection_count(handle);
            const names = [];
            for (let i = 0; i < count; i++) {
                const ptr = wasm._kc_embdex_db_collection_name(handle, i);
                if (!ptr) throw new Error("Unable to enumerate collections");
                names.push(wasm.UTF8ToString(ptr));
            }
            return names;
        },

        /**
         * Return the configured numeric dimension of one collection.
         * @param {string} collection Semantic collection name.
         * @return {number} Dimension or zero if not found.
         */
        dimension(collection) {
            return withText(collection, d =>
                wasm._kc_embdex_db_dimension(valid(), d));
        },

        /**
         * Return the comparison metric of one semantic collection.
         * @param {string} collection Semantic collection name.
         * @return {number} Metric constant or zero if unavailable.
         */
        metric(collection) {
            return withText(collection, d =>
                wasm._kc_embdex_db_metric(valid(), d));
        },

        /**
         * Insert or replace one reference and its numeric vector.
         * @param {string} collection Target collection.
         * @param {string} id Stable logical ID.
         * @param {string} reference Reference phrase.
         * @param {Float32Array} vector Numeric coordinates.
         * @return {void} None.
         */
        set(collection, id, reference, vector) {
            if (!(vector instanceof Float32Array) ||
                vector.length !== this.dimension(collection))
                throw new TypeError("Invalid collection vector dimension");
            return withText(collection, d => withText(id, i =>
                withText(reference, r => {
                    const ptr = allocate(vector.byteLength);
                    try {
                        wasm.HEAPF32.set(vector, ptr / 4);
                        check(wasm._kc_embdex_db_set(valid(), d, i, r, ptr));
                    } finally { wasm._free(ptr); }
                })));
        },

        /**
         * Get or set the JSON metadata shared by all references of one ID.
         * Read with two arguments; pass an object to replace the document or
         * null to remove it. Metadata is included in exported databases.
         * @param {string} collection Target collection.
         * @param {string} id Logical record identifier.
         * @param {?object} metadata Optional metadata document.
         * @return {?object|void} Metadata when reading; otherwise none.
         */
        meta(collection, id, metadata) {
            return withText(collection, c => withText(id, i => {
                if (arguments.length < 3) {
                    const out = allocate(4);
                    try {
                        check(wasm._kc_embdex_db_meta_get(valid(), c, i, out));
                        const ptr = uint(out);
                        return ptr ? JSON.parse(wasm.UTF8ToString(ptr)) : null;
                    } finally { wasm._free(out); }
                }
                if (metadata === null)
                    return check(wasm._kc_embdex_db_meta_set(valid(), c, i, 0));
                if (typeof metadata !== "object" || Array.isArray(metadata))
                    throw new TypeError("Expected metadata object");
                const json = JSON.stringify(metadata);
                if (typeof json !== "string")
                    throw new TypeError("Invalid metadata");
                return withText(json, value =>
                    check(wasm._kc_embdex_db_meta_set(valid(), c, i, value)));
            }));
        },

        /**
         * Delete one logical ID and every associated reference.
         * @param {string} collection Target collection.
         * @param {string} id Logical ID.
         * @return {void} None.
         */
        del(collection, id) {
            return withText(collection, d => withText(id, i =>
                check(wasm._kc_embdex_db_del(valid(), d, i))));
        },

        /**
         * List distinct Records in stable ID order, including metadata.
         * Filter field values use exact JSON equality. Pagination applies
         * after filtering and the total includes records outside the page.
         * @param {string} collection Target collection.
         * @param {object} options Offset, limit and metadata filter.
         * @return {object} Total, offset, limit and Record summaries.
         */
        records(collection, {limit = 20, offset = 0, filter} = {}) {
            if (!Number.isSafeInteger(limit) || limit < 0 ||
                limit > 0xffffffff || !Number.isSafeInteger(offset) ||
                offset < 0 || offset > 0xffffffff)
                throw new TypeError("Invalid record pagination");
            return withText(collection, c => withFilter(filter, f => {
                const total = allocate(4);
                const records = [];
                const callback = wasm.addFunction(ptr => {
                    const metadata = uint(ptr + 4);
                    records.push({
                        id: string(uint(ptr)),
                        metadata: metadata ? JSON.parse(string(metadata)) :
                            null,
                        references: uint(ptr + 8)
                    });
                    return 0;
                }, "iii");
                try {
                    check(wasm._kc_embdex_db_records(valid(), c, f,
                        offset, limit, callback, 0, total));
                    return {total: uint(total), limit, offset, records};
                } finally {
                    wasm.removeFunction(callback);
                    wasm._free(total);
                }
            }));
        },

        /**
         * Return the references belonging to one record.
         * @param {string} collection Target collection.
         * @param {string} id Logical ID.
         * @return {Array<object>} Stored reference records.
         */
        get(collection, id) {
            return withText(collection, d => withText(id, i =>
                collect(callback => wasm._kc_embdex_db_get(
                    valid(), d, i, callback, 0))));
        },

        /**
         * Search one collection using supplied numeric coordinates.
         * @param {string} collection Target collection.
         * @param {Float32Array} vector Query vector.
         * @param {object} options Optional search options.
         * @return {Array<object>} Ranked matching references.
         */
        search(collection, vector, {limit = 10, threshold, filter} = {}) {
            if (threshold === undefined)
                threshold = this.metric(collection) === 3 ? Infinity : -Infinity;
            if (!(vector instanceof Float32Array) ||
                vector.length !== this.dimension(collection) ||
                !Number.isSafeInteger(limit) || limit < 0 ||
                typeof threshold !== "number" || Number.isNaN(threshold))
                throw new TypeError("Invalid query");
            return withText(collection, d => withFilter(filter, f => {
                const ptr = allocate(vector.byteLength);
                try {
                    wasm.HEAPF32.set(vector, ptr / 4);
                    return collect(callback =>
                        wasm._kc_embdex_db_search(valid(), d, ptr,
                            limit, threshold, f, callback, 0));
                } finally { wasm._free(ptr); }
            }));
        },

        /**
         * Export a portable database snapshot.
         * @return {Uint8Array} Independent database bytes.
         */
        export() {
            const out = allocate(4), size = allocate(4);
            try {
                check(wasm._kc_embdex_db_export(valid(), out, size));
                return wasm.HEAPU8.slice(uint(out),
                    uint(out) + uint(size));
            } finally {
                wasm._free(size);
                wasm._free(out);
            }
        },

        /**
         * Release the database and all of its native resources.
         * @return {void} None.
         */
        close() {
            if (handle) {
                wasm._kc_embdex_db_close(handle);
                handle = 0;
            }
        }
    };
};

export default embdex;
