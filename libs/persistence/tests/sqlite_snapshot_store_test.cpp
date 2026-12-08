/*
 * Copyright (c) 2026 GrepX Private Limited (grepx.sg). All rights reserved.
 * This file is part of the GrepX platform and is proprietary and confidential.
 * Unauthorised copying, use, modification or distribution is strictly prohibited.
 */

#include "nexus/persistence/sqlite_snapshot_store.hpp"
#include <cassert>
#include <cstdio>
#include <iostream>

using namespace nexus;

namespace {

// The schema is created outside the store (python/create_schema.py in production): make it here for each test file.
void fresh(const char* path) {
    std::remove(path);
    sqlite3* db = nullptr;
    sqlite3_open(path, &db);
    sqlite3_exec(db, "CREATE TABLE nexus_rows (table_name TEXT NOT NULL, row_key TEXT NOT NULL, fields TEXT NOT NULL, "
                     "version INTEGER NOT NULL DEFAULT 1, PRIMARY KEY (table_name, row_key));", nullptr, nullptr, nullptr);
    sqlite3_close(db);
}

domain::RowPtr row_with(std::string key, std::int64_t amount, std::string currency) {
    return std::make_shared<const domain::Row>(
        domain::RowKey{std::move(key)},
        std::unordered_map<std::string, domain::Value>{
            {"amount", domain::Value{amount}},
            {"currency", domain::Value{std::move(currency)}},
        });
}

void test_upsert_then_select_matching() {
    fresh("test_basic.db");
    persistence::SqliteSnapshotStore store("test_basic.db");
    const domain::TableName table{"t"};

    store.upsert(table, row_with("a", 50, "EUR"));
    store.upsert(table, row_with("b", 150, "USD"));

    auto pred = std::make_shared<const domain::Predicate>(
        domain::Predicate{.node = domain::Comparison{"amount", domain::CompareOp::Gt,
                                                       domain::Value{std::int64_t{100}}}});
    auto results = store.select(table, pred);
    assert(results.size() == 1);
    assert(results[0]->key() == domain::RowKey{"b"});
    std::remove("test_basic.db");
    std::cout << "test_upsert_then_select_matching: OK\n";
}

void test_upsert_same_key_replaces() {
    fresh("test_replace.db");
    persistence::SqliteSnapshotStore store("test_replace.db");
    const domain::TableName table{"t"};

    store.upsert(table, row_with("a", 50, "EUR"));
    store.upsert(table, row_with("a", 999, "GBP"));

    auto results = store.select(table, domain::Predicate::always_true());
    assert(results.size() == 1);
    assert(std::get<std::int64_t>(*results[0]->find("amount")) == 999);
    assert(std::get<std::string>(*results[0]->find("currency")) == "GBP");
    std::remove("test_replace.db");
    std::cout << "test_upsert_same_key_replaces: OK\n";
}

// THE actual persistence proof: open a store, write, close it (process
// A). Open a brand-new store instance pointed at the same file (process
// B, simulated by a fresh object here) and confirm the data is still
// there. This is what "persisted" means, not just "worked while the
// process was alive."
void test_data_survives_store_destruction_and_reopen() {
    const std::string path = "test_persistence.db";
    fresh(path.c_str());

    {
        persistence::SqliteSnapshotStore store(path);
        store.upsert(domain::TableName{"transactions"}, row_with("tx-1", 200, "USD"));
    } // store destructs here — connection closed, exactly like a process exiting

    {
        persistence::SqliteSnapshotStore reopened(path); // fresh instance, same file
        auto results = reopened.select(domain::TableName{"transactions"},
                                        domain::Predicate::always_true());
        assert(results.size() == 1);
        assert(results[0]->key() == domain::RowKey{"tx-1"});
        assert(std::get<std::int64_t>(*results[0]->find("amount")) == 200);
    }

    std::remove(path.c_str());
    std::cout << "test_data_survives_store_destruction_and_reopen: OK\n";
}

} // namespace

// A request's answer is polled by transaction_id: the store fetches that one row by key (and still applies every
// other condition), and a key that is not there finds nothing.
void test_select_by_transaction_id_is_a_key_lookup() {
    fresh("test_key.db");
    persistence::SqliteSnapshotStore store("test_key.db");
    const domain::TableName table{"t"};
    auto with_tx = [](std::string key, std::string status) {
        return std::make_shared<const domain::Row>(domain::RowKey{key},
            std::unordered_map<std::string, domain::Value>{{"transaction_id", domain::Value{key}}, {"status", domain::Value{std::move(status)}}});
    };
    for (int i = 0; i < 50; ++i) store.upsert(table, with_tx("k" + std::to_string(i), "NEW"));
    store.upsert(table, with_tx("x", "ACCEPTED"));
    auto eq = [](std::string field, std::string value) {
        return std::make_shared<const domain::Predicate>(domain::Predicate{.node = domain::Comparison{std::move(field), domain::CompareOp::Eq, domain::Value{std::move(value)}}});
    };
    auto both = [](domain::PredicatePtr l, domain::PredicatePtr r) {
        return std::make_shared<const domain::Predicate>(domain::Predicate{.node = domain::And{std::move(l), std::move(r)}});
    };
    auto one = store.select(table, eq("transaction_id", "x"));
    assert(one.size() == 1 && one[0]->key() == domain::RowKey{"x"});
    assert(store.select(table, both(eq("status", "ACCEPTED"), eq("transaction_id", "x"))).size() == 1);
    assert(store.select(table, both(eq("transaction_id", "x"), eq("status", "NEW"))).empty());
    assert(store.select(table, eq("transaction_id", "missing")).empty());
    assert(store.select(table, eq("status", "NEW")).size() == 50);
    std::remove("test_key.db");
    std::cout << "test_select_by_transaction_id_is_a_key_lookup: OK\n";
}

int main() {
    test_select_by_transaction_id_is_a_key_lookup();
    test_upsert_then_select_matching();
    test_upsert_same_key_replaces();
    test_data_survives_store_destruction_and_reopen();
    std::cout << "persistence/sqlite_snapshot_store: all tests passed\n";
    return 0;
}
