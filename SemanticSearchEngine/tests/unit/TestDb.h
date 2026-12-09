#pragma once

// Creates a throwaway PostgreSQL database for tests and drops it afterwards.
// Connection settings come from the same environment variables as the server
// (DB_HOST, DB_PORT, DB_USER, DB_PASSWORD; a .env file is honoured). Tests that
// need it call GTEST_SKIP() when no server is reachable.
#include <gtest/gtest.h>
#include <unistd.h>

#include <memory>
#include <string>

#include "config/Config.h"
#include "database/Database.h"

class TestDb
{
public:
    static TestDb& instance()
    {
        static TestDb db;
        return db;
    }

    bool available() const { return db_ != nullptr; }
    Database& db() { return *db_; }
    const Config& config() const { return config_; }
    const std::string& error() const { return error_; }

    // Empties every table (keeps the schema) between tests.
    void truncateAll()
    {
        auto c = db_->pool().acquire();
        c->exec("TRUNCATE documents, chunks, search_history, excluded_paths RESTART IDENTITY CASCADE");
        c->exec("UPDATE index_state SET generation = 0");
    }

    ~TestDb()
    {
        if (!db_) return;
        db_.reset();
        try
        {
            pg::Pool admin(spec("postgres"), 1);
            auto c = admin.acquire();
            c->exec("DROP DATABASE IF EXISTS " + name_ + " WITH (FORCE)");
        }
        catch (...)
        {
        }
    }

private:
    TestDb()
    {
        try
        {
            config_ = Config::fromEnvironment();
            name_ = "sse_test_" + std::to_string(::getpid());
            {
                pg::Pool admin(spec("postgres"), 1);
                auto c = admin.acquire();
                c->exec("DROP DATABASE IF EXISTS " + name_ + " WITH (FORCE)");
                c->exec("CREATE DATABASE " + name_);
            }
            config_.dbName = name_;
            db_ = std::make_unique<Database>(spec(name_), 4);
            db_->migrate(std::string(SSE_SOURCE_DIR) + "/sql/migrations");
        }
        catch (const std::exception& e)
        {
            error_ = e.what();
            db_.reset();
        }
    }

    pg::ConnectionSpec spec(const std::string& dbname) const
    {
        return pg::ConnectionSpec{config_.dbHost, config_.dbPort, dbname, config_.dbUser, config_.dbPassword};
    }

    Config config_;
    std::string name_;
    std::string error_;
    std::unique_ptr<Database> db_;
};

#define REQUIRE_DB()                                                                                                   \
    if (!TestDb::instance().available())                                                                               \
    GTEST_SKIP() << "PostgreSQL not available (" << TestDb::instance().error() << ")"
