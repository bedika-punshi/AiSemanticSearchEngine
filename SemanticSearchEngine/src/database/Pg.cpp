#include "database/Pg.h"

#include <libpq-fe.h>

#include <cstdlib>

#include "util/Log.h"

namespace pg
{
namespace
{
std::string escapeArrayItem(const std::string& s)
{
    std::string out = "\"";
    for (char c : s)
    {
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

[[noreturn]] void throwFrom(pg_conn* conn, PGresult* res, const std::string& context)
{
    std::string state;
    if (res)
    {
        const char* s = PQresultErrorField(res, PG_DIAG_SQLSTATE);
        if (s) state = s;
    }
    std::string msg = context + ": " + (res ? PQresultErrorMessage(res) : PQerrorMessage(conn));
    if (res) PQclear(res);
    while (!msg.empty() && (msg.back() == '\n' || msg.back() == ' ')) msg.pop_back();
    throw Error(msg, state);
}
} // namespace

Param Param::textArray(const std::vector<std::string>& items)
{
    std::string out = "{";
    for (size_t i = 0; i < items.size(); ++i)
    {
        if (i) out.push_back(',');
        out += escapeArrayItem(items[i]);
    }
    out.push_back('}');
    return text(out);
}

Param Param::int64Array(const std::vector<long long>& items)
{
    std::string out = "{";
    for (size_t i = 0; i < items.size(); ++i)
    {
        if (i) out.push_back(',');
        out += std::to_string(items[i]);
    }
    out.push_back('}');
    return text(out);
}

// ------------------------------------------------------------------ Result
Result::~Result()
{
    if (res_) PQclear(res_);
}

Result& Result::operator=(Result&& o) noexcept
{
    if (this != &o)
    {
        if (res_) PQclear(res_);
        res_ = o.res_;
        o.res_ = nullptr;
    }
    return *this;
}

int Result::rows() const { return res_ ? PQntuples(res_) : 0; }
bool Result::isNull(int r, int c) const { return PQgetisnull(res_, r, c) != 0; }
std::string Result::str(int r, int c) const { return std::string(PQgetvalue(res_, r, c), PQgetlength(res_, r, c)); }
long long Result::i64(int r, int c) const { return std::strtoll(PQgetvalue(res_, r, c), nullptr, 10); }
double Result::f64(int r, int c) const { return std::strtod(PQgetvalue(res_, r, c), nullptr); }
bool Result::boolean(int r, int c) const { return PQgetvalue(res_, r, c)[0] == 't'; }
std::string Result::bytes(int r, int c) const { return str(r, c); }
long long Result::affected() const
{
    const char* n = PQcmdTuples(res_);
    return (n && *n) ? std::strtoll(n, nullptr, 10) : 0;
}

// ------------------------------------------------------------------ Connection
Connection::~Connection()
{
    if (conn_) PQfinish(conn_);
}

bool Connection::ok() const { return conn_ && PQstatus(conn_) == CONNECTION_OK; }
void Connection::reset() { PQreset(conn_); }

Result Connection::exec(const std::string& sql, const std::vector<Param>& params, bool binaryResult)
{
    std::vector<const char*> values(params.size());
    std::vector<int> lengths(params.size());
    std::vector<int> formats(params.size());
    for (size_t i = 0; i < params.size(); ++i)
    {
        values[i] = params[i].isNull ? nullptr : params[i].value.data();
        lengths[i] = static_cast<int>(params[i].value.size());
        formats[i] = params[i].binary ? 1 : 0;
    }
    PGresult* res = PQexecParams(conn_, sql.c_str(), static_cast<int>(params.size()), nullptr,
                                 params.empty() ? nullptr : values.data(), params.empty() ? nullptr : lengths.data(),
                                 params.empty() ? nullptr : formats.data(), binaryResult ? 1 : 0);
    const auto st = res ? PQresultStatus(res) : PGRES_FATAL_ERROR;
    if (st != PGRES_COMMAND_OK && st != PGRES_TUPLES_OK) throwFrom(conn_, res, "query failed");
    return Result(res);
}

void Connection::execScript(const std::string& sql)
{
    PGresult* res = PQexec(conn_, sql.c_str());
    const auto st = res ? PQresultStatus(res) : PGRES_FATAL_ERROR;
    if (st != PGRES_COMMAND_OK && st != PGRES_TUPLES_OK) throwFrom(conn_, res, "script failed");
    PQclear(res);
}

void Connection::copyIn(const std::string& copySql, const std::string& rows)
{
    PGresult* res = PQexec(conn_, copySql.c_str());
    if (!res || PQresultStatus(res) != PGRES_COPY_IN) throwFrom(conn_, res, "COPY start failed");
    PQclear(res);
    // Send in 1 MiB pieces.
    constexpr size_t kPiece = 1 << 20;
    for (size_t off = 0; off < rows.size(); off += kPiece)
    {
        const size_t n = std::min(kPiece, rows.size() - off);
        if (PQputCopyData(conn_, rows.data() + off, static_cast<int>(n)) != 1)
            throwFrom(conn_, nullptr, "COPY data failed");
    }
    if (PQputCopyEnd(conn_, nullptr) != 1) throwFrom(conn_, nullptr, "COPY end failed");
    PGresult* last = nullptr;
    while (PGresult* r = PQgetResult(conn_))
    {
        if (last) PQclear(last);
        last = r;
    }
    if (!last || PQresultStatus(last) != PGRES_COMMAND_OK) throwFrom(conn_, last, "COPY failed");
    PQclear(last);
}

void Connection::appendCopyText(std::string& out, const std::string& field)
{
    for (char c : field)
    {
        switch (c)
        {
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            case '\0': break; // text columns cannot hold NUL
            default: out.push_back(c);
        }
    }
}

void Connection::appendCopyBytea(std::string& out, const std::string& raw)
{
    static const char* digits = "0123456789abcdef";
    out += "\\\\x"; // COPY-escaped "\x" prefix of bytea hex format
    for (unsigned char c : raw)
    {
        out.push_back(digits[c >> 4]);
        out.push_back(digits[c & 15]);
    }
}

// ------------------------------------------------------------------ Transaction
Transaction::Transaction(Connection& c) : conn_(c) { conn_.exec("BEGIN"); }

Transaction::~Transaction()
{
    if (!done_)
    {
        try
        {
            conn_.exec("ROLLBACK");
        }
        catch (...)
        {
        }
    }
}

void Transaction::commit()
{
    conn_.exec("COMMIT");
    done_ = true;
}

// ------------------------------------------------------------------ Pool
Pool::Pool(const ConnectionSpec& spec, int size) : spec_(spec), size_(size)
{
    if (size_ < 1) throw std::invalid_argument("pool size must be >= 1");
    // Fail fast if the database is unreachable.
    idle_.push_back(connect());
    created_ = 1;
}

Pool::~Pool() = default;

std::unique_ptr<Connection> Pool::connect()
{
    std::vector<const char*> keys, values;
    auto add = [&](const char* k, const std::string& v)
    {
        if (!v.empty())
        {
            keys.push_back(k);
            values.push_back(v.c_str());
        }
    };
    add("host", spec_.host);
    add("port", spec_.port);
    add("dbname", spec_.dbname);
    add("user", spec_.user);
    add("password", spec_.password);
    add("application_name", spec_.applicationName);
    keys.push_back("connect_timeout");
    values.push_back("10");
    keys.push_back(nullptr);
    values.push_back(nullptr);
    pg_conn* c = PQconnectdbParams(keys.data(), values.data(), 0);
    if (!c || PQstatus(c) != CONNECTION_OK)
    {
        std::string msg = c ? PQerrorMessage(c) : "out of memory";
        if (c) PQfinish(c);
        while (!msg.empty() && (msg.back() == '\n' || msg.back() == ' ')) msg.pop_back();
        throw Error("cannot connect to PostgreSQL at " + spec_.host + ":" + spec_.port + "/" + spec_.dbname + ": " +
                    msg);
    }
    // Server NOTICEs ("relation ... already exists, skipping") go to the debug log
    // instead of libpq's default of printing to stderr.
    PQsetNoticeProcessor(
        c,
        [](void*, const char* message)
        {
            std::string m(message);
            while (!m.empty() && m.back() == '\n') m.pop_back();
            LOG_DEBUG("db", m);
        },
        nullptr);
    return std::make_unique<Connection>(c);
}

Pool::Lease Pool::acquire(std::chrono::milliseconds timeout)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (idle_.empty() && created_ < size_)
    {
        ++created_;
        lock.unlock();
        try
        {
            return Lease(this, connect());
        }
        catch (...)
        {
            std::lock_guard<std::mutex> relock(mutex_);
            --created_;
            throw;
        }
    }
    if (!cv_.wait_for(lock, timeout, [this] { return !idle_.empty(); }))
        throw Error("timed out waiting for a database connection");
    auto c = std::move(idle_.back());
    idle_.pop_back();
    lock.unlock();
    if (!c->ok()) c->reset(); // reconnect after a server restart
    if (!c->ok())
    {
        std::lock_guard<std::mutex> relock(mutex_);
        --created_;
        cv_.notify_one();
        throw Error("database connection lost and reconnect failed");
    }
    return Lease(this, std::move(c));
}

void Pool::release(std::unique_ptr<Connection> c)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        idle_.push_back(std::move(c));
    }
    cv_.notify_one();
}

Pool::Lease::~Lease()
{
    if (pool_ && conn_) pool_->release(std::move(conn_));
}
} // namespace pg
