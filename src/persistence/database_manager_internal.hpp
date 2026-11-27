#pragma once

#include "persistence/database_manager.hpp"
#include <SQLiteCpp/SQLiteCpp.h>
#include <memory>
#include <mutex>

namespace dailycard::persistence {

struct DatabaseManager::Impl {
    mutable std::mutex mutex;
    std::unique_ptr<SQLite::Database> db;
};

} // namespace dailycard::persistence
