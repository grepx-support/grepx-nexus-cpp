/*
 * Copyright (c) 2026 GrepX Private Limited (grepx.sg). All rights reserved.
 * This file is part of the GrepX platform and is proprietary and confidential.
 * Unauthorised copying, use, modification or distribution is strictly prohibited.
 */

// select with transaction_id = X answers from the primary-key index (one row read, not the table) and gives exactly
// the rows a full read gives: alone or AND-ed with more, a row whose key differs from its transaction id still found,
// a missing row found missing; the store opens in WAL mode. Then a timing over 20,000 request rows of 8 KB.
#include "nexus/persistence/sqlite_snapshot_store.hpp"
#include <cassert>
#include <chrono>
#include <cstdio>
#include <iostream>

using namespace nexus;

namespace {

const char* SCHEMA =
    "CREATE TABLE IF NOT EXISTS nexus_rows (table_name TEXT, row_key TEXT, fields TEXT, version INTEGER DEFAULT 1,"
    " PRIMARY KEY (table_name, row_key));"
    "CREATE TABLE IF NOT EXISTS outbox (id INTEGER PRIMARY KEY AUTOINCREMENT, table_name TEXT NOT NULL, transaction_id TEXT NOT NULL,"
    " from_status TEXT, to_status TEXT NOT NULL, fields TEXT NOT NULL, occurred_at TEXT NOT NULL, published_at TEXT);";

void schema(const std::string& path) {
    sqlite3* db = nullptr;
    sqlite3_open(path.c_str(), &db);
    sqlite3_exec(db, SCHEMA, nullptr, nullptr, nullptr);
    sqlite3_close(db);
}

domain::RowPtr req(const std::string& key, const std::string& tx, const std::string& status, std::size_t pad = 0) {
    return std::make_shared<const domain::Row>(domain::RowKey{key}, std::unordered_map<std::string, domain::Value>{
        {"transaction_id", domain::Value{tx}}, {"status", domain::Value{status}}, {"answer", domain::Value{std::string(pad, 'x')}}});
}

domain::PredicatePtr eq(const std::string& f, const std::string& v) {
    return std::make_shared<const domain::Predicate>(domain::Predicate{.node = domain::Comparison{f, domain::CompareOp::Eq, domain::Value{v}}});
}

domain::PredicatePtr both(domain::PredicatePtr a, domain::PredicatePtr b) {
    return std::make_shared<const domain::Predicate>(domain::Predicate{.node = domain::And{std::move(a), std::move(b)}});
}

void test_pinned_select_is_exact() {
    const std::string path = "test_pinned.db";
    std::remove(path.c_str());
    schema(path);
    persistence::SqliteSnapshotStore store(path);
    const domain::TableName t{"job_requests"};
    store.upsert(t, req("k1", "k1", "ACCEPTED"));
    store.upsert(t, req("k2", "k2", "NEW"));
    store.upsert(t, req("odd", "k9", "ACCEPTED"));            // key and transaction id differ

    auto one = store.select(t, eq("transaction_id", "k1"));
    assert(one.size() == 1 && one[0]->key() == domain::RowKey{"k1"});
    assert(store.select(t, both(eq("transaction_id", "k2"), eq("status", "ACCEPTED"))).empty());   // not answered yet
    assert(store.select(t, both(eq("status", "NEW"), eq("transaction_id", "k2"))).size() == 1);
    auto odd = store.select(t, eq("transaction_id", "k9"));   // no row keyed k9: the full read finds it
    assert(odd.size() == 1 && odd[0]->key() == domain::RowKey{"odd"});
    assert(store.select(t, eq("transaction_id", "nope")).empty());
    assert(store.select(domain::TableName{"other"}, eq("transaction_id", "k1")).empty());

    sqlite3* db = nullptr;                                    // the file is in WAL mode
    sqlite3_open(path.c_str(), &db);
    sqlite3_stmt* st = nullptr;
    sqlite3_prepare_v2(db, "PRAGMA journal_mode", -1, &st, nullptr);
    sqlite3_step(st);
    std::string mode(reinterpret_cast<const char*>(sqlite3_column_text(st, 0)));
    sqlite3_finalize(st);
    sqlite3_close(db);
    assert(mode == "wal");
    std::remove(path.c_str());
    std::cout << "test_pinned_select_is_exact: OK\n";
}

void timing() {
    const std::string path = "test_timing.db";
    std::remove(path.c_str());
    schema(path);
    persistence::SqliteSnapshotStore store(path);
    const domain::TableName t{"job_requests"};
    for (int i = 0; i < 20000; ++i) store.upsert(t, req("r" + std::to_string(i), "r" + std::to_string(i), "ACCEPTED", 8000));
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 200; ++i) assert(store.select(t, eq("transaction_id", "r" + std::to_string(i * 97))).size() == 1);
    auto pinned = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 200;
    t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 5; ++i) assert(store.select(t, eq("status", "ACCEPTED")).size() == 20000);
    auto full = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 5;
    std::cout << "timing over 20000 rows of 8 KB: by transaction id " << pinned << " ms, reading the table " << full << " ms\n";
    std::remove(path.c_str());
}

} // namespace

int main() {
    test_pinned_select_is_exact();
    timing();
    return 0;
}
