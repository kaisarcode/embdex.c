/**
 * Collections in the example database, analogous to tables in SQL.
 * Each collection has its own records and vector index.
 * Select one collection explicitly when searching or evaluating.
 */
export const collections = Object.freeze({
    data: ["analyze", "filter", "sort", "calculate", "compare"],
    documents: ["summarize", "search", "save", "open", "delete",
        "rename", "translate", "share", "download", "upload", "print", "archive"],
    planning: ["schedule", "remind", "create-task", "list-tasks",
        "create-note", "list-notes"],
    interface: ["navigate", "help", "settings", "dark-mode",
        "light-mode", "language"],
    storage: ["export", "backup", "restore"]
});

export function collectionForId(id) {
    return Object.keys(collections).find(name => collections[name].includes(id));
}

export function casesForCollection(cases, name) {
    return cases.filter(item => item.category === "negative" ||
        (item.expected.length > 0 &&
            item.expected.every(id => collections[name]?.includes(id))));
}
