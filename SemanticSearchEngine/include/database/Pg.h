#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

struct pg_conn;
struct pg_result;

// Thin RAII layer over libpq. Every statement is parameterised ($1, $2, ...);
// values are never spliced into SQL text.
namespace pg
{
class Error : public std::runtime_error
{
public:
    Error(const std::string& message, std::string sqlState = "")
        : std::runtime_error(message), sqlState_(std::move(sqlState))
    {
    }
    const std::string& sqlState() const { return sqlState_; }

private:
    std::string sqlState_;
};

struct Param
{
    std::string value;
    bool isNull = false;
    bool binary = false;

    static Param text(std::string v) { return Param{std::move(v), false, false}; }
    static Param int64(long long v) { return Param{std::to_string(v), false, false}; }
    static Param null() { return Param{"", true, false}; }
    static Param bytes(std::string raw) { return Param{std::move(raw), false, true}; }
    // Postgres array literal for text[] / bigint[] parameters ('{"a","b"}').
    static Param textArray(const std::vector<std::string>& items);
    static Param int64Array(const std::vector<long long>& items);
};

class Result
{
public:
    explicit Result(pg_result* r = nullptr) : res_(r) {}
    ~Result();
    Result(Result&& o) noexcept : res_(o.res_) { o.res_ = nullptr; }
    Result& operator=(Result&& o) noexcept;
    Result(const Result&) = delete;
    Result& operator=(const Result&) = delete;

    int rows() const;
    bool isNull(int row, int col) const;
    std::string str(int row, int col) const;
    long long i64(int row, int col) const;
    double f64(int row, int col) const;
    bool boolean(int row, int col) const;
    // Raw bytes of a binary-format column.
    std::string bytes(int row, int col) const;
    long long affected() const;

private:
    pg_result* res_;
};

class Connection
{
public:
    explicit Connection(pg_conn* c) : conn_(c) {}
    ~Connection();
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;

    // Executes one statement. binaryResult: all columns returned in binary format.
    Result exec(const std::string& sql, const std::vector<Param>& params = {}, bool binaryResult = false);

    // Runs a script with several statements (migrations). No parameters.
    void execScript(const std::string& sql);

    // COPY ... FROM STDIN (text format); rows must already be COPY-escaped.
    void copyIn(const std::string& copySql, const std::string& rows);

    bool ok() const;
    void reset();
    pg_conn* raw() { return conn_; }

    // COPY text-format escaping of a single field.
    static void appendCopyText(std::string& out, const std::string& field);
    static void appendCopyBytea(std::string& out, const std::string& raw);

private:
    pg_conn* conn_;
};

// RAII transaction: rolls back unless commit() is called.
class Transaction
{
public:
    explicit Transaction(Connection& c);
    ~Transaction();
    void commit();

private:
    Connection& conn_;
    bool done_ = false;
};

struct ConnectionSpec
{
    std::string host, port, dbname, user, password;
    std::string applicationName = "semantic_search_engine";
};

// Fixed-size pool. acquire() blocks until a connection is free.
class Pool
{
public:
    Pool(const ConnectionSpec& spec, int size);
    ~Pool();

    class Lease
    {
    public:
        Lease(Pool* p, std::unique_ptr<Connection> c) : pool_(p), conn_(std::move(c)) {}
        Lease(Lease&& o) noexcept = default;
        ~Lease();
        Connection& operator*() { return *conn_; }
        Connection* operator->() { return conn_.get(); }

    private:
        Pool* pool_;
        std::unique_ptr<Connection> conn_;
    };

    Lease acquire(std::chrono::milliseconds timeout = std::chrono::seconds(30));
    int size() const { return size_; }

private:
    std::unique_ptr<Connection> connect();
    void release(std::unique_ptr<Connection> c);

    ConnectionSpec spec_;
    int size_;
    int created_ = 0;
    std::vector<std::unique_ptr<Connection>> idle_;
    std::mutex mutex_;
    std::condition_variable cv_;
};
} // namespace pg
