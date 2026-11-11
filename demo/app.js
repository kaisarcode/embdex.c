/**
 * app.js - Embdex browser playground.
 * Summary: Presents dataset indexing, semantic search, and benchmark evidence.
 *
 * Author:  KaisarCode
 * Website: https://kaisarcode.com
 * License: https://www.gnu.org/licenses/lgpl-3.0.html
 */

const worker = new Worker(new URL("./worker.js", import.meta.url), {type: "module"});
const pending = new Map();
let sequence = 0;
let busy = false;
let loaded = false;
let benchmarkId = 0;
let benchmarkRunning = false;
let lastBenchmark = null;
let currentCollection = "";
let activeLanguage = "en";
let controlsBound = false;
let browsedRecords = [];

/**
 * Find one interface element.
 * @param {string} id Element identifier.
 * @return {HTMLElement} Element.
 */
function get(id) { return document.getElementById(id); }

/**
 * Show the application only when its initial data is available.
 * @param {boolean} active Whether setup is in progress.
 * @param {string} message Preparation status.
 * @return {void} None.
 */
function loading(active, message = "Preparing the demo…") {
    document.body.classList.toggle("is-loading", active);
    get("loading").hidden = !active;
    get("loading-message").textContent = message;
    if (active) get("loading-retry").hidden = true;
}

/**
 * Display progress and resolve completed background requests.
 * @param {MessageEvent} event Worker reply.
 * @return {void} Nothing.
 */
worker.onmessage = event => {
    const {id, error, result, progress} = event.data;
    const request = pending.get(id);
    if (!request) return;
    if (progress) {
        if (id === benchmarkId && benchmarkRunning) {
            const fraction = progress.total ? progress.done / progress.total : 0;
            get("benchmark-progress-bar").value = fraction * 100;
            get("benchmark-progress-label").textContent =
                progress.done + " / " + progress.total + " cases evaluated";
            get("benchmark-progress-percent").textContent =
                Math.round(fraction * 100) + "%";
        }
        get("progress").value = progress.total ?
            progress.done / progress.total * 100 : 0;
        get("progress-label").textContent =
            progress.stage + ": " + progress.done + " / " + progress.total;
        if (document.body.classList.contains("is-loading")) {
            get("loading-message").textContent = progress.stage;
            get("loading-progress").value = get("progress").value;
        }
        return;
    }
    pending.delete(id);
    if (error) request.reject(new Error(error));
    else request.resolve(result);
};

/**
 * Reject pending operations after an unrecoverable worker error.
 * @param {ErrorEvent} event Browser worker error.
 * @return {void} Nothing.
 */
worker.onerror = event => {
    for (const request of pending.values())
        request.reject(new Error(event.message || "Worker unavailable"));
    pending.clear();
    errorMessage(event.message || "WebAssembly worker unavailable");
};

/**
 * Send a command to the worker.
 * @param {string} type Operation type.
 * @param {object} payload Operation input.
 * @param {Function} onStart Optional request identifier callback.
 * @return {Promise<unknown>} Result.
 */
function call(type, payload = {}, onStart) {
    return new Promise((resolve, reject) => {
        const id = ++sequence;
        pending.set(id, {resolve, reject});
        onStart?.(id);
        try {
            worker.postMessage({id, type, payload});
        } catch (error) {
            pending.delete(id);
            reject(error);
        }
    });
}

/**
 * Display an operation failure.
 * @param {string} message Error detail.
 * @return {void} Nothing.
 */
function errorMessage(message) {
    get("error").textContent = message;
    get("error").hidden = false;
}

/**
 * Disable conflicting actions during a long operation.
 * @param {Function} action Async user action.
 * @return {Promise<void>} Nothing.
 */
async function run(action) {
    if (busy) return;
    busy = true;
    for (const item of document.querySelectorAll("button, input, select, textarea"))
        if (!(benchmarkRunning && item.id === "benchmark-run"))
            item.disabled = true;
    try {
        await action();
        get("error").hidden = true;
    } catch (error) {
        errorMessage(error?.message || String(error));
    } finally {
        busy = false;
        for (const item of document.querySelectorAll("button, input, select, textarea"))
            item.disabled = false;
        get("benchmark-export").disabled = !lastBenchmark;
    }
}

/**
 * Render a compact numeric metric.
 * @param {HTMLElement} target Parent.
 * @param {string} title Description.
 * @param {string|number} value Metric value.
 * @return {void} Nothing.
 */
function metric(target, title, value) {
    const card = document.createElement("div");
    card.className = "metric";
    const number = document.createElement("strong");
    number.textContent = String(value);
    const label = document.createElement("span");
    label.textContent = title;
    card.append(number, label);
    target.append(card);
}

/**
 * Format a millisecond duration.
 * @param {number} ms Duration.
 * @return {string} Human-readable time.
 */
function duration(ms) { return ms.toFixed(2) + " ms"; }

/**
 * Render database indexing outcomes.
 * @param {object} data Load result.
 * @return {void} Nothing.
 */
function showDataset(data) {
    loaded = true;
    currentCollection = data.collection;
    const collectionSelect = get("collection");
    collectionSelect.replaceChildren(...data.collections.map(name =>
        new Option(name.split("-").at(-1), name)));
    collectionSelect.value = data.collection;
    activeLanguage = data.language;
    get("language").querySelector('option[value="imported"]')?.remove();
    get("language").value = data.language;
    lastBenchmark = null;
    get("benchmark-export").disabled = true;
    get("benchmark-rows").replaceChildren();
    get("benchmark-metrics").replaceChildren();
    get("dataset-summary").textContent =
        "Active: " + (data.language === "es" ? "Español" : "English");
    get("status").textContent = "Ready to try";
    get("ready-message").textContent = "Examples ready - search, benchmark, or edit records";
    get("case-count").textContent = data.cases + " cases for this collection";
    get("progress").value = 100;
    get("progress-label").textContent = "Ready";
    const stats = get("dataset-metrics");
    stats.replaceChildren();
    for (const [label, value] of [
        ["Records", data.records], ["References", data.references],
        ["Dimensions", data.dimension], [data.prepared ? "Load time" : "Indexing time", duration(data.ms)],
        ["Snapshot size", (data.bytes / 1024).toFixed(1) + " KiB"]
    ]) metric(stats, label, value);
    get("record-id").value = "analyze";
    get("description").value = data.language === "es" ?
        "Analizar conjuntos de datos." : "Analyze datasets and extract insights.";
    get("reference").value = data.language === "es" ?
        "Inspecciona los datos cuidadosamente" : "Inspect the dataset carefully";
    get("query").value = data.language === "es" ?
        "Analiza los datos" : "Analyze the dataset";
}

/**
 * Render search records or editable references as plain text.
 * @param {HTMLElement} target Results container.
 * @param {Array<object>} rows Search or record result.
 * @return {void} Nothing.
 */
function renderRows(target, rows) {
    target.replaceChildren();
    if (!rows.length) {
        target.textContent = "No matching records.";
        return;
    }
    for (const row of rows) {
        const item = document.createElement("div");
        item.className = "result-row";
        const id = document.createElement("strong");
        id.textContent = row.id;
        const reference = document.createElement("span");
        reference.className = "reference";
        reference.textContent = row.description ?? row.reference;
        const score = document.createElement("small");
        score.textContent = row.score === undefined ? "" :
            Number(row.score).toFixed(4);
        item.append(id, reference, score);
        target.append(item);
    }
}

/**
 * Display records from the currently active Embdex database.
 * @param {Array<object>} records Stored entries.
 * @return {void} None.
 */
function showRecordBrowser(records) {
    browsedRecords = records;
    filterRecordBrowser();
}

/**
 * Filter and select records without requiring their IDs in advance.
 * @return {void} None.
 */
function filterRecordBrowser() {
    const target = get("records-list");
    const needle = get("records-filter").value.trim().toLocaleLowerCase();
    const matching = browsedRecords.filter(row =>
        row.id.toLocaleLowerCase().includes(needle) ||
        row.reference.toLocaleLowerCase().includes(needle) ||
        row.description?.toLocaleLowerCase().includes(needle));
    const ids = new Map();
    for (const row of matching) {
        if (!ids.has(row.id))
            ids.set(row.id, {description: row.description ?? "",
                references: []});
        ids.get(row.id).references.push(row.reference);
    }
    get("records-count").textContent =
        ids.size + " records · " + matching.length + " references";
    target.replaceChildren();
    if (!matching.length) {
        target.textContent = activeLanguage === "imported" ?
            "This imported database has no known record IDs. Use Get entry with an ID, or search its contents." :
            "No records match your filter.";
        return;
    }
    for (const [id, {description, references}] of ids) {
        const button = document.createElement("button");
        button.type = "button";
        button.className = "record-choice";
        const name = document.createElement("strong");
        name.textContent = id;
        const summary = document.createElement("span");
        summary.textContent = description || references.join(" · ");
        button.append(name, summary);
        button.addEventListener("click", () => {
            for (const item of target.querySelectorAll(".record-choice"))
                item.classList.toggle("selected", item === button);
            get("record-id").value = id;
            get("description").value = description;
            get("reference").value = references[0];
            renderRows(get("record-result"),
                browsedRecords.filter(row => row.id === id)
                    .map(({id, reference}) => ({id, reference})));
            get("record-time").textContent =
                references.length + " matching reference(s)";
        });
        target.append(button);
    }
}

/**
 * Fetch the contents of the database currently open in the worker.
 * @return {Promise<void>} None.
 */
async function refreshRecords() {
    showRecordBrowser(await call("list"));
}

/**
 * Render benchmark results and per-case failures.
 * @param {object} report Completed benchmark.
 * @return {void} Nothing.
 */
function showBenchmark(report) {
    lastBenchmark = {...report, generatedAt: new Date().toISOString()};
    const stats = get("benchmark-metrics");
    stats.replaceChildren();

    /**
     * Format a score ratio as a percentage.
     * @param {?number} ratio Score ratio or absent value.
     * @return {string} Percentage text or N/A.
     */
    const value = ratio => ratio === null ? "N/A" :
        (ratio * 100).toFixed(1) + "%";
    for (const [label, number] of [
        ["Top-1", value(report.metrics.top1)],
        ["Returned in top 5", value(report.metrics.recall)],
        ["Queries tested", report.metrics.positives],
        ["Median latency", duration(report.metrics.medianMs)],
        ["P95 latency", duration(report.metrics.p95Ms)]
    ]) metric(stats, label, number);
    const fraction = report.total ? report.completed / report.total : 0;
    get("benchmark-progress-bar").value = fraction * 100;
    get("benchmark-progress-label").textContent =
        report.completed + " / " + report.total + " cases evaluated" +
        (report.stopped ? " (stopped)" : " (complete)");
    get("benchmark-progress-percent").textContent =
        Math.round(fraction * 100) + "%";
    get("case-count").textContent = report.completed + " / " + report.total +
        " evaluated" + (report.stopped ? " (stopped)" : "");
    const target = get("benchmark-rows");
    target.replaceChildren();
    for (const item of report.rows) {
        const row = document.createElement("tr");
        for (const value of [
            item.category, item.query, item.expected.join(", ") || "None",
            item.predicted.join(", ") || "None",
            item.recall ? "Pass" : "Miss", duration(item.latencyMs)
        ]) {
            const cell = document.createElement("td");
            cell.textContent = value;
            row.append(cell);
        }
        row.className = item.recall ? "pass" : "fail";
        target.append(row);
    }
}

/**
 * Download a local browser-created artifact.
 * @param {BlobPart} body Artifact bytes.
 * @param {string} name Filename.
 * @param {string} mime MIME type.
 * @return {void} Nothing.
 */
function download(body, name, mime) {
    const url = URL.createObjectURL(new Blob([body], {type: mime}));
    const anchor = document.createElement("a");
    anchor.href = url;
    anchor.download = name;
    anchor.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
}

/**
 * Register the dataset, search, benchmark and CRUD actions.
 * @return {void} Nothing.
 */
function bind() {
    get("records-filter").addEventListener("input", filterRecordBrowser);
    get("collection").addEventListener("change", () => run(async () => {
        const selected = get("collection").value;
        const previous = currentCollection;
        try {
            const result = await call("collection", {collection: selected});
            currentCollection = result.collection;
            get("case-count").textContent = result.cases + " cases for this collection";
            get("dataset-summary").textContent = "Active: " +
                (activeLanguage === "es" ? "Español" : "English") +
                " / " + selected.split("-").at(-1);
            get("dataset-metrics").replaceChildren();
            const stats = get("dataset-metrics");
            for (const [label, value] of [
                ["Records", result.records], ["References", result.references],
                ["Dimensions", result.dimension]
            ]) metric(stats, label, value);
            get("benchmark-metrics").replaceChildren();
            get("benchmark-rows").replaceChildren();
            get("benchmark-progress").hidden = true;
            lastBenchmark = null;
            get("benchmark-export").disabled = true;
            get("record-result").textContent = "Select a record operation.";
            get("search-results").textContent = "Search within the selected collection.";
            await refreshRecords();
        } catch (error) {
            get("collection").value = previous;
            throw error;
        }
    }));
    for (const tab of document.querySelectorAll("[data-tab]"))
        tab.addEventListener("click", () => {
            if (tab.dataset.tab === "records")
                run(refreshRecords);
            for (const button of document.querySelectorAll("[data-tab]")) {
                const selected = button === tab;
                button.classList.toggle("active", selected);
                button.setAttribute("aria-pressed", String(selected));
                get("panel-" + button.dataset.tab).hidden = !selected;
            }
        });
    get("language").addEventListener("change", () => {
        const selected = get("language").value;
        if (selected === activeLanguage) return;
        run(async () => {
            loading(true, "Loading " +
                (selected === "es" ? "Spanish" : "English") + " examples…");
            try {
                const data = await call("load", {language: selected});
                showDataset(data);
                const result = await call("search", {
                    query: get("query").value, limit: Number(get("limit").value)
                });
                renderRows(get("search-results"), result.records);
                get("search-time").textContent = duration(result.totalMs);
                get("record-result").textContent = "Select a record operation.";
                get("record-time").textContent = "";
                await refreshRecords();
            } catch (error) {
                get("language").value = activeLanguage;
                throw error;
            } finally {
                loading(false);
            }
        });
    });
    get("search").addEventListener("click", () => run(async () => {
        const result = await call("search", {
            query: get("query").value,
            limit: Number(get("limit").value)
        });
        renderRows(get("search-results"), result.records);
        get("search-time").textContent = duration(result.totalMs) +
            " (embedding " + duration(result.embeddedMs) +
            ", retrieval " + duration(result.searchMs) + ")";
    }));
    get("benchmark-run").addEventListener("click", async () => {
        if (benchmarkRunning) {
            worker.postMessage({type: "stop", payload: {id: benchmarkId}});
            get("benchmark-progress-label").textContent = "Stopping after current case…";
            return;
        }
        if (busy) return;
        benchmarkRunning = true;
        get("benchmark-run").textContent = "Stop benchmark";
        get("benchmark-progress").hidden = false;
        get("benchmark-progress-bar").value = 0;
        get("benchmark-progress-percent").textContent = "0%";
        get("benchmark-progress-label").textContent = "0 cases evaluated · Preparing…";
        get("benchmark-metrics").replaceChildren();
        get("benchmark-rows").replaceChildren();
        lastBenchmark = null;
        try {
            await run(async () => {
                const report = await call("benchmark", {
                    limit: Number(get("case-limit").value),
                    repeats: Number(get("benchmark-repeats").value)
                }, id => { benchmarkId = id; });
                showBenchmark(report);
            });
        } finally {
            benchmarkRunning = false;
            benchmarkId = 0;
            get("benchmark-run").textContent = "Run benchmark";
        }
    });
    get("benchmark-export").addEventListener("click", () => {
        if (!lastBenchmark) return;
        download(JSON.stringify(lastBenchmark, null, 2),
            "embdex-" + lastBenchmark.language + "-benchmark.json",
            "application/json");
    });
    get("save").addEventListener("click", () => run(async () => {
        const result = await call("set", {
            id: get("record-id").value.trim(),
            reference: get("reference").value.trim(),
            description: get("description").value.trim()
        });
        renderRows(get("record-result"), result.records);
        await refreshRecords();
        get("record-time").textContent = result.action +
            " · total " + duration(result.totalMs) +
            " (embedding " + duration(result.embedMs) +
            ", database write " + duration(result.writeMs) + ")";
    }));
    get("replace").addEventListener("click", () => run(async () => {
        const result = await call("replace", {
            id: get("record-id").value.trim(),
            reference: get("reference").value.trim(),
            description: get("description").value.trim()
        });
        renderRows(get("record-result"), result.records);
        get("record-time").textContent = result.action +
            " · total " + duration(result.totalMs) +
            " (embedding " + duration(result.embedMs) +
            ", database replacement " + duration(result.writeMs) + ")";
        await refreshRecords();
    }));
    get("get").addEventListener("click", () => run(async () => {
        const result = await call("get", {id: get("record-id").value.trim()});
        get("description").value = result.description;
        renderRows(get("record-result"), result.records);
        get("record-time").textContent = "Record lookup: " +
            duration(result.totalMs);
    }));
    get("delete").addEventListener("click", () => run(async () => {
        const result = await call("delete", {id: get("record-id").value.trim()});
        get("record-result").textContent = "Deleted: " + result.deleted;
        await refreshRecords();
        get("record-time").textContent = "Database delete: " +
            duration(result.totalMs);
    }));
    get("export").addEventListener("click", () => run(async () => {
        const result = await call("export");
        download(result.bytes, "embdex-database-" +
            (activeLanguage || "imported") + ".bin", "application/octet-stream");
    }));
    get("import").addEventListener("click", () => get("import-file").click());
    get("import-file").addEventListener("change", event => run(async () => {
        const file = event.target.files[0];
        if (!file) return;
        const result = await call("import", {
            bytes: await file.arrayBuffer()
        });
        currentCollection = result.collection;
        const selector = get("collection");
        selector.replaceChildren(...result.collections.map(name =>
            new Option(name, name)));
        selector.value = result.collection;
        activeLanguage = "imported";
        if (!get("language").querySelector('option[value="imported"]'))
            get("language").add(new Option("Imported database", "imported"));
        get("language").value = "imported";
        loaded = true;
        lastBenchmark = null;
        get("dataset-summary").textContent = "Active: imported database";
        get("dataset-metrics").replaceChildren();
        get("case-count").textContent = "No benchmark dataset";
        get("benchmark-metrics").replaceChildren();
        get("benchmark-rows").replaceChildren();
        get("status").textContent = "Ready to try";
        get("ready-message").textContent = "Database imported - try a search";
        await refreshRecords();
        get("progress-label").textContent = "Imported " + result.collections.length +
            " collection(s); ready to search";
        event.target.value = "";
    }));
}

/**
 * Initialize the page and load the default English evaluation dataset.
 * @return {Promise<void>} Nothing.
 */
async function main() {
    if (!controlsBound) {
        bind();
        controlsBound = true;
    }
    loading(true);
    try {
        const data = await call("load", {language: "en"});
        showDataset(data);
        loading(true, "Preparing your first search…");
        const result = await call("search", {
            query: get("query").value, limit: 5
        });
        renderRows(get("search-results"), result.records);
        get("search-time").textContent = duration(result.totalMs);
        await refreshRecords();
        get("error").hidden = true;
        loading(false);
    } catch (error) {
        const message = error?.message || String(error);
        errorMessage(message);
        loading(true, "Unable to load the example database: " + message);
        get("loading-retry").hidden = false;
    }
}

get("loading-retry").addEventListener("click", () => main());
main();
