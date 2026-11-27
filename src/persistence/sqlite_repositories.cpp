#include "persistence/sqlite_repositories.hpp"

#include "dailycard/domain/card_text_policy.hpp"
#include "persistence/database_manager_internal.hpp"
#include <cctype>
#include <cstdlib>
#include <map>
#include <string>
#include <utility>

namespace dailycard::persistence {

namespace {

std::string toLowerAscii(std::string_view sv) {
    std::string out(sv.size(), '\0');
    for (std::size_t i = 0; i < sv.size(); ++i) {
        out[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(sv[i])));
    }
    return out;
}

domain::Card readCardColumns(SQLite::Statement& q) {
    domain::Card c;
    c.id = q.getColumn(0).getString();
    c.groupId = q.getColumn(1).getString();
    c.domain = q.getColumn(2).getString();
    c.stepIndex = q.getColumn(3).getInt();
    c.stepTotal = q.getColumn(4).getInt();
    c.title = q.getColumn(5).getString();
    c.body = q.getColumn(6).getString();
    c.charCount = static_cast<std::size_t>(q.getColumn(7).getInt64());
    c.topicKey = q.getColumn(8).getString();
    c.sourceUrl = q.getColumn(9).getString();
    return c;
}

void upsertKv(SQLite::Database& db,
              const std::string& key,
              const std::string& value,
              const std::string& updatedAt) {
    SQLite::Statement stmt(
        db,
        "INSERT INTO app_kv_settings(key, value, updated_at) VALUES (?, ?, ?) "
        "ON CONFLICT(key) DO UPDATE SET value = excluded.value, updated_at = excluded.updated_at;");
    stmt.bind(1, key);
    stmt.bind(2, value);
    stmt.bind(3, updatedAt);
    stmt.exec();
}

std::map<std::string, std::string> loadAllKv(SQLite::Database& db) {
    std::map<std::string, std::string> kv;
    SQLite::Statement stmt(db, "SELECT key, value FROM app_kv_settings;");
    while (stmt.executeStep()) {
        kv.emplace(stmt.getColumn(0).getString(), stmt.getColumn(1).getString());
    }
    return kv;
}

} // namespace

// --- SqliteCardRepository ---

SqliteCardRepository::SqliteCardRepository(std::shared_ptr<DatabaseManager> dbManager,
                                           std::shared_ptr<IClock> clock)
    : dbManager_(std::move(dbManager)), clock_(std::move(clock)) {}

Result<std::optional<domain::Card>> SqliteCardRepository::peekFrontCard() {
    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", "Database not initialized");
    }

    try {
        SQLite::Statement q(
            *impl.db,
            "SELECT id, group_id, domain, step_index, step_total, title, body, char_count, "
            "topic_key, source_url "
            "FROM cards WHERE status = 'buffered' ORDER BY queue_order ASC LIMIT 1;");
        if (!q.executeStep()) {
            return std::optional<domain::Card>{std::nullopt};
        }
        return std::optional<domain::Card>{readCardColumns(q)};
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", ex.what(), ex.getErrorCode());
    }
}

VoidResult SqliteCardRepository::consumeFrontCardAtomic(const ports::ConsumeFrontSpec& spec) {
    if (spec.expectedCardId.empty() || spec.cycleId.empty()) {
        return fail(ErrorCode::InvalidArgument,
                    "SqliteCardRepository",
                    "expectedCardId and cycleId must not be empty");
    }

    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", "Database not initialized");
    }

    try {
        SQLite::Transaction tx(*impl.db);

        // Step 1: Verify the actual head of the buffered queue inside the same transaction!
        SQLite::Statement frontStmt(
            *impl.db,
            "SELECT id FROM cards WHERE status = 'buffered' ORDER BY queue_order ASC LIMIT 1;");
        if (!frontStmt.executeStep()) {
            return fail(ErrorCode::NotFound,
                        "SqliteCardRepository",
                        "Buffer queue is currently empty");
        }
        const std::string actualFrontId = frontStmt.getColumn(0).getString();
        frontStmt.reset();
        if (actualFrontId != spec.expectedCardId) {
            return fail(ErrorCode::InvalidArgument,
                        "SqliteCardRepository",
                        "Card ID '" + spec.expectedCardId +
                            "' does not match actual front card '" + actualFrontId + "'");
        }

        // Step 2: Transition card status.
        const char* statusStr =
            (spec.reason == domain::ConsumeReason::CheckedIn) ? "checked_in" : "marked_known";
        const std::string ts =
            spec.consumedAtIso.empty() ? clock_->utcNowIso8601() : spec.consumedAtIso;

        SQLite::Statement upd(
            *impl.db,
            "UPDATE cards SET status = ?, consumed_at = ?, consumed_cycle = ? "
            "WHERE id = ? AND status = 'buffered';");
        upd.bind(1, statusStr);
        upd.bind(2, ts);
        upd.bind(3, spec.cycleId);
        upd.bind(4, spec.expectedCardId);
        const int changed = upd.exec();
        if (changed != 1) {
            return fail(ErrorCode::NotFound,
                        "SqliteCardRepository",
                        "Front card disappeared before update");
        }

        // Step 3: Idempotently record check-in cycle within the exact same transaction.
        if (spec.recordCycleCheckIn) {
            SQLite::Statement chk(
                *impl.db,
                "INSERT OR IGNORE INTO checkin_cycles(cycle_id, checked_in_at) VALUES (?, ?);");
            chk.bind(1, spec.cycleId);
            chk.bind(2, ts);
            chk.exec();
        }

        tx.commit();
        return VoidResult::ok();
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", ex.what(), ex.getErrorCode());
    }
}

VoidResult SqliteCardRepository::restoreCardToFront(const std::string& cardId) {
    if (cardId.empty()) {
        return fail(ErrorCode::InvalidArgument, "SqliteCardRepository", "cardId must not be empty");
    }

    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", "Database not initialized");
    }

    try {
        SQLite::Transaction tx(*impl.db);
        SQLite::Statement upd(
            *impl.db,
            "UPDATE cards "
            "SET status = 'buffered', "
            "    queue_order = (SELECT COALESCE(MIN(queue_order), 1) - 1 "
            "                   FROM cards WHERE status = 'buffered'), "
            "    consumed_at = NULL, "
            "    consumed_cycle = NULL "
            "WHERE id = ? AND status != 'buffered';");
        upd.bind(1, cardId);
        if (upd.exec() == 0) {
            return fail(ErrorCode::NotFound,
                        "SqliteCardRepository",
                        "Consumed card not found: " + cardId);
        }
        tx.commit();
        return VoidResult::ok();
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", ex.what(), ex.getErrorCode());
    }
}

Result<std::size_t> SqliteCardRepository::countBufferedCards() {
    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", "Database not initialized");
    }

    try {
        SQLite::Statement q(*impl.db, "SELECT COUNT(*) FROM cards WHERE status = 'buffered';");
        q.executeStep();
        return static_cast<std::size_t>(q.getColumn(0).getInt64());
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", ex.what(), ex.getErrorCode());
    }
}

Result<std::size_t> SqliteCardRepository::countConsumedCards() {
    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", "Database not initialized");
    }

    try {
        SQLite::Statement q(*impl.db, "SELECT COUNT(*) FROM cards WHERE status != 'buffered';");
        q.executeStep();
        return static_cast<std::size_t>(q.getColumn(0).getInt64());
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", ex.what(), ex.getErrorCode());
    }
}

VoidResult SqliteCardRepository::appendCardGroups(const std::vector<domain::CardGroup>& groups) {
    if (groups.empty()) {
        return VoidResult::ok();
    }

    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", "Database not initialized");
    }

    try {
        SQLite::Transaction tx(*impl.db);

        SQLite::Statement maxQ(*impl.db, "SELECT COALESCE(MAX(queue_order), 0) FROM cards;");
        maxQ.executeStep();
        std::int64_t nextOrder = maxQ.getColumn(0).getInt64();
        maxQ.reset();

        const std::string nowIso = clock_->utcNowIso8601();

        SQLite::Statement grpIns(
            *impl.db,
            "INSERT INTO card_groups(group_id, domain, created_at) VALUES (?, ?, ?);");
        SQLite::Statement cardIns(
            *impl.db,
            "INSERT INTO cards(id, group_id, domain, step_index, step_total, title, body, "
            "char_count, topic_key, source_url, status, queue_order) "
            "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 'buffered', ?);");

        for (const auto& grp : groups) {
            grpIns.bind(1, grp.groupId);
            grpIns.bind(2, grp.domain);
            grpIns.bind(3, nowIso);
            grpIns.exec();
            grpIns.reset();

            for (const auto& c : grp.cards) {
                ++nextOrder;
                cardIns.bind(1, c.id);
                cardIns.bind(2, grp.groupId);
                cardIns.bind(3, c.domain.empty() ? grp.domain : c.domain);
                cardIns.bind(4, c.stepIndex);
                cardIns.bind(5, c.stepTotal);
                cardIns.bind(6, c.title);
                cardIns.bind(7, c.body);
                cardIns.bind(8, static_cast<std::int64_t>(c.charCount));
                cardIns.bind(9, c.topicKey);
                cardIns.bind(10, c.sourceUrl);
                cardIns.bind(11, nextOrder);
                cardIns.exec();
                cardIns.reset();
            }
        }

        tx.commit();
        return VoidResult::ok();
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", ex.what(), ex.getErrorCode());
    }
}

Result<std::vector<domain::HistoryItem>> SqliteCardRepository::queryHistory(
    const domain::HistoryFilter& filter) {
    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", "Database not initialized");
    }

    try {
        std::string sql =
            "SELECT id, group_id, domain, step_index, step_total, title, body, char_count, "
            "topic_key, source_url, status, COALESCE(consumed_at, ''), COALESCE(consumed_cycle, '') "
            "FROM cards WHERE status != 'buffered' ";

        std::vector<std::string> bindStrings;
        if (filter.reason.has_value()) {
            sql += "AND status = ? ";
            bindStrings.push_back(*filter.reason == domain::ConsumeReason::CheckedIn
                                      ? "checked_in"
                                      : "marked_known");
        }

        const std::string domLower =
            toLowerAscii(domain::CardTextPolicy::trimAsciiWhitespace(filter.domain));
        if (!domLower.empty() && domLower != "all") {
            sql += "AND LOWER(domain) LIKE ? ";
            bindStrings.push_back("%" + domLower + "%");
        }

        const std::string kw = domain::CardTextPolicy::trimAsciiWhitespace(filter.keyword);
        if (!kw.empty()) {
            sql += "AND (title LIKE ? OR body LIKE ? OR domain LIKE ?) ";
            const std::string pat = "%" + kw + "%";
            bindStrings.push_back(pat);
            bindStrings.push_back(pat);
            bindStrings.push_back(pat);
        }

        const std::size_t limit = (filter.limit == 0U || filter.limit > 1000U) ? 200U : filter.limit;
        sql += "ORDER BY consumed_at DESC, queue_order DESC LIMIT ?;";

        SQLite::Statement q(*impl.db, sql);
        int bindIdx = 1;
        for (const auto& s : bindStrings) {
            q.bind(bindIdx++, s);
        }
        q.bind(bindIdx, static_cast<std::int64_t>(limit));

        std::vector<domain::HistoryItem> out;
        while (q.executeStep()) {
            domain::HistoryItem item;
            item.card = readCardColumns(q);
            const std::string status = q.getColumn(10).getString();
            item.reason = (status == "checked_in") ? domain::ConsumeReason::CheckedIn
                                                   : domain::ConsumeReason::MarkedKnown;
            item.consumedAtIso = q.getColumn(11).getString();
            item.cycleId = q.getColumn(12).getString();
            out.push_back(std::move(item));
        }
        return out;
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", ex.what(), ex.getErrorCode());
    }
}

Result<std::vector<domain::TopicFingerprint>> SqliteCardRepository::listAllTopicFingerprints() {
    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", "Database not initialized");
    }

    try {
        SQLite::Statement q(*impl.db, "SELECT domain, topic_key, title FROM cards ORDER BY rowid ASC;");
        std::vector<domain::TopicFingerprint> out;
        while (q.executeStep()) {
            domain::TopicFingerprint fp;
            fp.domain = q.getColumn(0).getString();
            fp.topicKey = q.getColumn(1).getString();
            fp.title = q.getColumn(2).getString();
            out.push_back(std::move(fp));
        }
        return out;
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteCardRepository", ex.what(), ex.getErrorCode());
    }
}

// --- SqliteCheckInRepository ---

SqliteCheckInRepository::SqliteCheckInRepository(std::shared_ptr<DatabaseManager> dbManager,
                                                 std::shared_ptr<IClock> clock)
    : dbManager_(std::move(dbManager)), clock_(std::move(clock)) {}

Result<bool> SqliteCheckInRepository::isCycleCheckedIn(const std::string& cycleId) {
    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteCheckInRepository", "Database not initialized");
    }

    try {
        SQLite::Statement q(*impl.db, "SELECT 1 FROM checkin_cycles WHERE cycle_id = ? LIMIT 1;");
        q.bind(1, cycleId);
        return q.executeStep();
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteCheckInRepository", ex.what(), ex.getErrorCode());
    }
}

VoidResult SqliteCheckInRepository::markCycleCheckedIn(const std::string& cycleId,
                                                       const std::string& checkedAtIso) {
    if (cycleId.empty()) {
        return fail(ErrorCode::InvalidArgument, "SqliteCheckInRepository", "cycleId must not be empty");
    }
    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteCheckInRepository", "Database not initialized");
    }

    try {
        SQLite::Statement ins(
            *impl.db,
            "INSERT OR IGNORE INTO checkin_cycles(cycle_id, checked_in_at) VALUES (?, ?);");
        ins.bind(1, cycleId);
        ins.bind(2, checkedAtIso.empty() ? clock_->utcNowIso8601() : checkedAtIso);
        ins.exec();
        return VoidResult::ok();
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteCheckInRepository", ex.what(), ex.getErrorCode());
    }
}

Result<int> SqliteCheckInRepository::countTotalCheckedCycles() {
    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteCheckInRepository", "Database not initialized");
    }

    try {
        SQLite::Statement q(*impl.db, "SELECT COUNT(*) FROM checkin_cycles;");
        q.executeStep();
        return q.getColumn(0).getInt();
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteCheckInRepository", ex.what(), ex.getErrorCode());
    }
}

Result<std::optional<std::string>> SqliteCheckInRepository::getLatestCheckedCycleId() {
    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteCheckInRepository", "Database not initialized");
    }

    try {
        SQLite::Statement q(
            *impl.db,
            "SELECT cycle_id FROM checkin_cycles ORDER BY cycle_id DESC LIMIT 1;");
        if (!q.executeStep()) {
            return std::optional<std::string>{std::nullopt};
        }
        return std::optional<std::string>{q.getColumn(0).getString()};
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteCheckInRepository", ex.what(), ex.getErrorCode());
    }
}

Result<std::optional<std::string>> SqliteCheckInRepository::getLastObservedCycleId() {
    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteCheckInRepository", "Database not initialized");
    }

    try {
        SQLite::Statement q(
            *impl.db,
            "SELECT value FROM app_kv_settings WHERE key = 'runtime.last_observed_cycle_id';");
        if (!q.executeStep()) {
            return std::optional<std::string>{std::nullopt};
        }
        return std::optional<std::string>{q.getColumn(0).getString()};
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteCheckInRepository", ex.what(), ex.getErrorCode());
    }
}

VoidResult SqliteCheckInRepository::setLastObservedCycleId(const std::string& cycleId) {
    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteCheckInRepository", "Database not initialized");
    }

    try {
        upsertKv(*impl.db, "runtime.last_observed_cycle_id", cycleId, clock_->utcNowIso8601());
        return VoidResult::ok();
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteCheckInRepository", ex.what(), ex.getErrorCode());
    }
}

// --- SqliteConfigRepository ---

SqliteConfigRepository::SqliteConfigRepository(
    std::shared_ptr<DatabaseManager> dbManager,
    std::shared_ptr<pal::ISecretObfuscator> secretObfuscator,
    std::shared_ptr<IClock> clock)
    : dbManager_(std::move(dbManager)),
      secretObfuscator_(std::move(secretObfuscator)),
      clock_(std::move(clock)) {}

Result<domain::AppSettings> SqliteConfigRepository::loadSettings() {
    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteConfigRepository", "Database not initialized");
    }

    try {
        const auto kv = loadAllKv(*impl.db);
        domain::AppSettings out;

        if (auto it = kv.find("llm.base_url"); it != kv.end() && !it->second.empty()) {
            out.llm.baseUrl = it->second;
        }
        if (auto it = kv.find("llm.api_key_cipher"); it != kv.end() && !it->second.empty()) {
            auto dec = secretObfuscator_->unprotect(it->second);
            if (!dec) {
                return Unexpected(dec.error());
            }
            out.llm.apiKey = std::move(*dec);
        }
        if (auto it = kv.find("llm.model"); it != kv.end() && !it->second.empty()) {
            out.llm.model = it->second;
        }
        if (auto it = kv.find("search.searxng_base_url"); it != kv.end()) {
            out.search.searxngBaseUrl = it->second;
        }
        if (auto it = kv.find("schedule.daily_reset_time"); it != kv.end() && !it->second.empty()) {
            out.dailyResetTime = it->second;
        }
        if (auto it = kv.find("ui.theme"); it != kv.end()) {
            if (it->second == "dark") {
                out.theme = domain::ThemeMode::Dark;
            } else if (it->second == "system") {
                out.theme = domain::ThemeMode::System;
            } else {
                out.theme = domain::ThemeMode::Light;
            }
        }
        return out;
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteConfigRepository", ex.what(), ex.getErrorCode());
    }
}

VoidResult SqliteConfigRepository::saveSettings(const domain::AppSettings& settings) {
    auto cipherRes = secretObfuscator_->protect(settings.llm.apiKey);
    if (!cipherRes) {
        return Unexpected(cipherRes.error());
    }

    const char* themeStr = "light";
    if (settings.theme == domain::ThemeMode::Dark) {
        themeStr = "dark";
    } else if (settings.theme == domain::ThemeMode::System) {
        themeStr = "system";
    }

    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError, "SqliteConfigRepository", "Database not initialized");
    }

    try {
        SQLite::Transaction tx(*impl.db);
        const std::string nowIso = clock_->utcNowIso8601();
        upsertKv(*impl.db, "llm.base_url", settings.llm.baseUrl, nowIso);
        upsertKv(*impl.db, "llm.api_key_cipher", *cipherRes, nowIso);
        upsertKv(*impl.db, "llm.model", settings.llm.model, nowIso);
        upsertKv(*impl.db, "search.searxng_base_url", settings.search.searxngBaseUrl, nowIso);
        upsertKv(*impl.db, "schedule.daily_reset_time", settings.dailyResetTime, nowIso);
        upsertKv(*impl.db, "ui.theme", themeStr, nowIso);
        tx.commit();
        return VoidResult::ok();
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError, "SqliteConfigRepository", ex.what(), ex.getErrorCode());
    }
}

// --- SqliteShellPreferencesStore ---

SqliteShellPreferencesStore::SqliteShellPreferencesStore(std::shared_ptr<DatabaseManager> dbManager,
                                                         std::shared_ptr<IClock> clock)
    : dbManager_(std::move(dbManager)), clock_(std::move(clock)) {}

Result<ports::ShellPreferences> SqliteShellPreferencesStore::loadPreferences() {
    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError,
                    "SqliteShellPreferencesStore",
                    "Database not initialized");
    }

    try {
        const auto kv = loadAllKv(*impl.db);
        ports::ShellPreferences prefs;
        if (auto it = kv.find("shell.pill_offset_right"); it != kv.end()) {
            prefs.pillOffsetRight = std::atoi(it->second.c_str());
        }
        if (auto it = kv.find("shell.pill_offset_top"); it != kv.end()) {
            prefs.pillOffsetTop = std::atoi(it->second.c_str());
        }
        if (auto it = kv.find("shell.minimized_to_tray"); it != kv.end()) {
            prefs.minimizedToTray = (it->second == "true" || it->second == "1");
        }
        return prefs;
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError,
                    "SqliteShellPreferencesStore",
                    ex.what(),
                    ex.getErrorCode());
    }
}

VoidResult SqliteShellPreferencesStore::savePreferences(const ports::ShellPreferences& prefs) {
    auto& impl = dbManager_->impl();
    std::lock_guard<std::mutex> lock(impl.mutex);
    if (impl.db == nullptr) {
        return fail(ErrorCode::StorageIoError,
                    "SqliteShellPreferencesStore",
                    "Database not initialized");
    }

    try {
        SQLite::Transaction tx(*impl.db);
        const std::string nowIso = clock_->utcNowIso8601();
        upsertKv(*impl.db,
                 "shell.pill_offset_right",
                 std::to_string(prefs.pillOffsetRight),
                 nowIso);
        upsertKv(*impl.db, "shell.pill_offset_top", std::to_string(prefs.pillOffsetTop), nowIso);
        upsertKv(*impl.db,
                 "shell.minimized_to_tray",
                 prefs.minimizedToTray ? "true" : "false",
                 nowIso);
        tx.commit();
        return VoidResult::ok();
    } catch (const SQLite::Exception& ex) {
        return fail(ErrorCode::StorageIoError,
                    "SqliteShellPreferencesStore",
                    ex.what(),
                    ex.getErrorCode());
    }
}

} // namespace dailycard::persistence
