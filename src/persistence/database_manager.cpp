#include "persistence/database_manager.hpp"
#include "persistence/database_manager_internal.hpp"

#include <filesystem>

namespace dailycard::persistence {

namespace {

constexpr const char* kSchemaV1Ddl = R"SQL(
CREATE TABLE IF NOT EXISTS schema_migrations (
    version         INTEGER PRIMARY KEY,
    applied_at      TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS card_groups (
    group_id        TEXT PRIMARY KEY,
    domain          TEXT NOT NULL,
    created_at      TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS cards (
    id              TEXT PRIMARY KEY,
    group_id        TEXT NOT NULL REFERENCES card_groups(group_id) ON DELETE CASCADE,
    domain          TEXT NOT NULL,
    step_index      INTEGER NOT NULL CHECK(step_index BETWEEN 1 AND 3),
    step_total      INTEGER NOT NULL DEFAULT 3 CHECK(step_total = 3),
    title           TEXT NOT NULL,
    body            TEXT NOT NULL,
    char_count      INTEGER NOT NULL CHECK(char_count BETWEEN 50 AND 200),
    topic_key       TEXT NOT NULL,
    source_url      TEXT NOT NULL DEFAULT '',
    status          TEXT NOT NULL DEFAULT 'buffered'
                        CHECK(status IN ('buffered', 'checked_in', 'marked_known')),
    queue_order     INTEGER NOT NULL,
    consumed_at     TEXT,
    consumed_cycle  TEXT
);

CREATE INDEX IF NOT EXISTS idx_cards_buffered_order
    ON cards(queue_order ASC) WHERE status = 'buffered';

CREATE INDEX IF NOT EXISTS idx_cards_consumed_time
    ON cards(consumed_at DESC) WHERE status != 'buffered';

CREATE INDEX IF NOT EXISTS idx_cards_topic_key
    ON cards(topic_key);

CREATE TABLE IF NOT EXISTS checkin_cycles (
    cycle_id        TEXT PRIMARY KEY,
    checked_in_at   TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS app_kv_settings (
    key             TEXT PRIMARY KEY,
    value           TEXT NOT NULL,
    updated_at      TEXT NOT NULL
);
)SQL";

} // namespace

DatabaseManager::DatabaseManager(const pal::IPlatformPaths& paths)
    : dbSpec_((paths.dataDir() / "dailycard.db").u8string()),
      impl_(std::make_unique<Impl>()) {}

DatabaseManager::DatabaseManager(std::string dbPathOrMemory)
    : dbSpec_(std::move(dbPathOrMemory)),
      impl_(std::make_unique<Impl>()) {}

DatabaseManager::~DatabaseManager() = default;

VoidResult DatabaseManager::initialize(const std::string& appliedAtIso) {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    if (impl_->db != nullptr) {
        return VoidResult::ok();
    }

    try {
        if (dbSpec_.empty()) {
            return fail(ErrorCode::InvalidArgument,
                        "DatabaseManager",
                        "Database path must not be empty");
        }
        if (dbSpec_ != ":memory:") {
            const auto p = std::filesystem::u8path(dbSpec_);
            if (p.has_parent_path()) {
                std::error_code ec;
                std::filesystem::create_directories(p.parent_path(), ec);
                if (ec) {
                    return fail(ErrorCode::StorageIoError,
                                "DatabaseManager",
                                "Failed to create database directory: " + ec.message());
                }
            }
        }

        auto db = std::make_unique<SQLite::Database>(
            dbSpec_, SQLite::OPEN_READWRITE | SQLite::OPEN_CREATE);
        db->exec("PRAGMA temp_store = MEMORY;");
        db->exec("PRAGMA journal_mode = WAL;");
        db->exec("PRAGMA synchronous = NORMAL;");
        db->exec("PRAGMA foreign_keys = ON;");
        db->exec("PRAGMA busy_timeout = 3000;");

        {
            SQLite::Transaction tx(*db);
            db->exec(kSchemaV1Ddl);
            SQLite::Statement ins(
                *db,
                "INSERT OR IGNORE INTO schema_migrations(version, applied_at) VALUES (1, ?);");
            ins.bind(1, appliedAtIso);
            ins.exec();
            tx.commit();
        }

        impl_->db = std::move(db);
        return VoidResult::ok();
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::SchemaMigrationFailed,
                    "DatabaseManager",
                    ex.what(),
                    ex.getErrorCode());
    } catch (const std::exception& ex) {
        return fail(ErrorCode::StorageIoError, "DatabaseManager", ex.what());
    }
}

} // namespace dailycard::persistence
