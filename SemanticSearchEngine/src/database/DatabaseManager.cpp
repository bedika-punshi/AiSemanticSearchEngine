#include "database/DatabaseManager.h"
#include <libpq-fe.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <algorithm>
#include <cctype>
#include <cstdlib>

DatabaseManager::DatabaseManager() = default;

DatabaseManager::~DatabaseManager()
{
    disconnect();
}

std::string DatabaseManager::parseConfigFile(const std::string& configPath)
{
    // Sensible defaults
    std::string host = "localhost";
    std::string port = "5432";
    std::string dbname = "semantic_search";
    std::string user = "postgres";
    std::string password = "postgres";

    std::ifstream file(configPath);
    if (!file.is_open())
    {
        std::cerr << "Warning: Configuration file '" << configPath << "' not found. Using defaults (host=" 
                  << host << ", port=" << port << ", dbname=" << dbname << ", user=" << user << ")." << std::endl;
    }
    else
    {
        std::string line;
        while (std::getline(file, line))
        {
            // Remove trailing comment
            size_t hashPos = line.find('#');
            if (hashPos != std::string::npos)
            {
                line = line.substr(0, hashPos);
            }

            // Trim leading/trailing whitespace
            line.erase(line.begin(), std::find_if(line.begin(), line.end(), [](unsigned char ch) {
                return !std::isspace(ch);
            }));
            line.erase(std::find_if(line.rbegin(), line.rend(), [](unsigned char ch) {
                return !std::isspace(ch);
            }).base(), line.end());

            if (line.empty())
            {
                continue;
            }

            size_t eqPos = line.find('=');
            if (eqPos == std::string::npos)
            {
                continue;
            }

            std::string key = line.substr(0, eqPos);
            std::string val = line.substr(eqPos + 1);

            // Trim key/val
            key.erase(key.begin(), std::find_if(key.begin(), key.end(), [](unsigned char ch) {
                return !std::isspace(ch);
            }));
            key.erase(std::find_if(key.rbegin(), key.rend(), [](unsigned char ch) {
                return !std::isspace(ch);
            }).base(), key.end());

            val.erase(val.begin(), std::find_if(val.begin(), val.end(), [](unsigned char ch) {
                return !std::isspace(ch);
            }));
            val.erase(std::find_if(val.rbegin(), val.rend(), [](unsigned char ch) {
                return !std::isspace(ch);
            }).base(), val.end());

            if (key == "host")
            {
                if (!val.empty()) host = val;
            }
            else if (key == "port")
            {
                bool isNumeric = !val.empty() && std::all_of(val.begin(), val.end(), ::isdigit);
                if (isNumeric)
                {
                    port = val;
                }
                else
                {
                    std::cerr << "Error: Invalid port value '" << val << "' in config. Falling back to default 5432." << std::endl;
                }
            }
            else if (key == "database" || key == "dbname")
            {
                if (!val.empty()) dbname = val;
            }
            else if (key == "username" || key == "user")
            {
                if (!val.empty()) user = val;
            }
            else if (key == "password")
            {
                password = val; // password can legally be empty
            }
            else
            {
                std::cerr << "Warning: Unknown configuration key '" << key << "' in config file." << std::endl;
            }
        }
    }

    return "host=" + host + " port=" + port + " dbname=" + dbname + " user=" + user + " password=" + password;
}

bool DatabaseManager::connect(const std::string& configPath)
{
    if (isConnected_)
    {
        return true;
    }

    std::string conninfo = parseConfigFile(configPath);

    conn_ = PQconnectdb(conninfo.c_str());

    if (PQstatus(conn_) != CONNECTION_OK)
    {
        std::cerr << "Database Connection Error: " << PQerrorMessage(conn_) << std::endl;
        PQfinish(conn_);
        conn_ = nullptr;
        isConnected_ = false;
        return false;
    }

    isConnected_ = true;
    return true;
}

bool DatabaseManager::disconnect()
{
    if (conn_)
    {
        PQfinish(conn_);
        conn_ = nullptr;
    }
    isConnected_ = false;
    preparedStatements_.clear();
    return true;
}

bool DatabaseManager::createTables()
{
    if (!isConnected_ || !conn_)
    {
        std::cerr << "Error: Not connected to database." << std::endl;
        return false;
    }

    const char* createDocumentsTable = 
        "CREATE TABLE IF NOT EXISTS documents ("
        "  id SERIAL PRIMARY KEY,"
        "  document_id INTEGER UNIQUE,"
        "  title TEXT,"
        "  file_path TEXT,"
        "  file_type TEXT,"
        "  author TEXT,"
        "  category TEXT,"
        "  tags TEXT,"
        "  file_size BIGINT,"
        "  created_at TIMESTAMP,"
        "  indexed_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,"
        "  checksum TEXT"
        ");";

    PGresult* res = PQexec(conn_, createDocumentsTable);
    if (PQresultStatus(res) != PGRES_COMMAND_OK)
    {
        std::cerr << "Error creating documents table: " << PQerrorMessage(conn_) << std::endl;
        PQclear(res);
        return false;
    }
    PQclear(res);

    // Alter table to add checksum dynamically if missing in pre-existing database
    const char* alterTableQuery = "ALTER TABLE documents ADD COLUMN IF NOT EXISTS checksum TEXT;";
    PGresult* alterRes = PQexec(conn_, alterTableQuery);
    if (alterRes)
    {
        PQclear(alterRes);
    }

    const char* createHistoryTable =
        "CREATE TABLE IF NOT EXISTS search_history ("
        "  id SERIAL PRIMARY KEY,"
        "  query TEXT,"
        "  searched_at TIMESTAMP DEFAULT CURRENT_TIMESTAMP,"
        "  result_count INTEGER"
        ");";

    res = PQexec(conn_, createHistoryTable);
    if (PQresultStatus(res) != PGRES_COMMAND_OK)
    {
        std::cerr << "Error creating search_history table: " << PQerrorMessage(conn_) << std::endl;
        PQclear(res);
        return false;
    }
    PQclear(res);

    return true;
}

bool DatabaseManager::insertDocument(const Document& doc)
{
    if (!isConnected_ || !conn_)
    {
        return false;
    }

    const char* stmtName = "insert_doc_v2";
    if (preparedStatements_.find(stmtName) == preparedStatements_.end())
    {
        const char* query =
            "INSERT INTO documents (document_id, title, file_path, file_type, author, category, tags, file_size, created_at, checksum) "
            "VALUES ($1, $2, $3, $4, $5, $6, $7, $8, CAST($9 AS TIMESTAMP), $10) "
            "ON CONFLICT (document_id) DO NOTHING;";
        PGresult* prepRes = PQprepare(conn_, stmtName, query, 10, nullptr);
        if (PQresultStatus(prepRes) != PGRES_COMMAND_OK)
        {
            std::cerr << "Error preparing statement " << stmtName << ": " << PQerrorMessage(conn_) << std::endl;
            PQclear(prepRes);
            return false;
        }
        PQclear(prepRes);
        preparedStatements_.insert(stmtName);
    }

    std::string idStr = std::to_string(doc.id);
    std::string sizeStr = std::to_string(doc.fileSize);

    std::string chk = doc.checksum;
    if (chk.empty() && !doc.content.empty())
    {
        unsigned long hash = 5381;
        for (char c : doc.content)
        {
            hash = ((hash << 5) + hash) + c;
        }
        std::stringstream ss;
        ss << std::hex << hash;
        chk = ss.str();
    }

    const char* paramValues[10] = {
        idStr.c_str(),
        doc.title.c_str(),
        doc.filePath.c_str(),
        doc.fileType.c_str(),
        doc.author.c_str(),
        doc.category.c_str(),
        doc.tags.c_str(),
        sizeStr.c_str(),
        doc.createdAt.c_str(),
        chk.c_str()
    };

    PGresult* res = PQexecPrepared(conn_, stmtName, 10, paramValues, nullptr, nullptr, 0);

    if (PQresultStatus(res) != PGRES_COMMAND_OK)
    {
        std::cerr << "Error inserting document: " << PQerrorMessage(conn_) << std::endl;
        PQclear(res);
        return false;
    }

    int affectedRows = std::atoi(PQcmdTuples(res));
    PQclear(res);

    if (affectedRows == 0)
    {
        std::cout << "Skipping duplicate:\n" << doc.title << "\n" << std::endl;
    }
    else
    {
        std::cout << "Inserted:\n" << doc.title << "\n" << std::endl;
    }

    return true;
}

bool DatabaseManager::updateDocument(const Document& doc)
{
    if (!isConnected_ || !conn_)
    {
        return false;
    }

    const char* stmtName = "update_doc";
    if (preparedStatements_.find(stmtName) == preparedStatements_.end())
    {
        const char* query =
            "UPDATE documents SET title = $2, file_path = $3, file_type = $4, author = $5, "
            "category = $6, tags = $7, file_size = $8, created_at = CAST($9 AS TIMESTAMP) "
            "WHERE document_id = $1;";
        PGresult* prepRes = PQprepare(conn_, stmtName, query, 9, nullptr);
        if (PQresultStatus(prepRes) != PGRES_COMMAND_OK)
        {
            std::cerr << "Error preparing statement " << stmtName << ": " << PQerrorMessage(conn_) << std::endl;
            PQclear(prepRes);
            return false;
        }
        PQclear(prepRes);
        preparedStatements_.insert(stmtName);
    }

    std::string idStr = std::to_string(doc.id);
    std::string sizeStr = std::to_string(doc.fileSize);

    const char* paramValues[9] = {
        idStr.c_str(),
        doc.title.c_str(),
        doc.filePath.c_str(),
        doc.fileType.c_str(),
        doc.author.c_str(),
        doc.category.c_str(),
        doc.tags.c_str(),
        sizeStr.c_str(),
        doc.createdAt.c_str()
    };

    PGresult* res = PQexecPrepared(conn_, stmtName, 9, paramValues, nullptr, nullptr, 0);

    if (PQresultStatus(res) != PGRES_COMMAND_OK)
    {
        std::cerr << "Error updating document: " << PQerrorMessage(conn_) << std::endl;
        PQclear(res);
        return false;
    }

    PQclear(res);
    return true;
}

bool DatabaseManager::deleteDocument(int documentId)
{
    if (!isConnected_ || !conn_)
    {
        return false;
    }

    const char* stmtName = "delete_doc";
    if (preparedStatements_.find(stmtName) == preparedStatements_.end())
    {
        const char* query = "DELETE FROM documents WHERE document_id = $1;";
        PGresult* prepRes = PQprepare(conn_, stmtName, query, 1, nullptr);
        if (PQresultStatus(prepRes) != PGRES_COMMAND_OK)
        {
            std::cerr << "Error preparing statement " << stmtName << ": " << PQerrorMessage(conn_) << std::endl;
            PQclear(prepRes);
            return false;
        }
        PQclear(prepRes);
        preparedStatements_.insert(stmtName);
    }

    std::string idStr = std::to_string(documentId);
    const char* paramValues[1] = { idStr.c_str() };

    PGresult* res = PQexecPrepared(conn_, stmtName, 1, paramValues, nullptr, nullptr, 0);

    if (PQresultStatus(res) != PGRES_COMMAND_OK)
    {
        std::cerr << "Error deleting document: " << PQerrorMessage(conn_) << std::endl;
        PQclear(res);
        return false;
    }

    PQclear(res);
    return true;
}

std::optional<Document> DatabaseManager::getDocument(int documentId)
{
    if (!isConnected_ || !conn_)
    {
        return std::nullopt;
    }

    const char* stmtName = "get_doc";
    if (preparedStatements_.find(stmtName) == preparedStatements_.end())
    {
        const char* query =
            "SELECT document_id, title, file_path, file_type, author, category, tags, file_size, created_at "
            "FROM documents WHERE document_id = $1;";
        PGresult* prepRes = PQprepare(conn_, stmtName, query, 1, nullptr);
        if (PQresultStatus(prepRes) != PGRES_COMMAND_OK)
        {
            std::cerr << "Error preparing statement " << stmtName << ": " << PQerrorMessage(conn_) << std::endl;
            PQclear(prepRes);
            return std::nullopt;
        }
        PQclear(prepRes);
        preparedStatements_.insert(stmtName);
    }

    std::string idStr = std::to_string(documentId);
    const char* paramValues[1] = { idStr.c_str() };

    PGresult* res = PQexecPrepared(conn_, stmtName, 1, paramValues, nullptr, nullptr, 0);

    if (PQresultStatus(res) != PGRES_TUPLES_OK || PQntuples(res) == 0)
    {
        PQclear(res);
        return std::nullopt;
    }

    Document doc;
    doc.id = std::atoi(PQgetvalue(res, 0, 0));
    doc.title = PQgetvalue(res, 0, 1);
    doc.filePath = PQgetvalue(res, 0, 2);
    doc.fileType = PQgetvalue(res, 0, 3);
    doc.author = PQgetvalue(res, 0, 4);
    doc.category = PQgetvalue(res, 0, 5);
    doc.tags = PQgetvalue(res, 0, 6);
    doc.fileSize = std::atoll(PQgetvalue(res, 0, 7));
    doc.createdAt = PQgetvalue(res, 0, 8);

    PQclear(res);
    return doc;
}

std::vector<Document> DatabaseManager::getAllDocuments()
{
    if (!isConnected_ || !conn_)
    {
        return {};
    }

    PGresult* res = PQexec(conn_, 
        "SELECT document_id, title, file_path, file_type, author, category, tags, file_size, created_at FROM documents;");

    if (PQresultStatus(res) != PGRES_TUPLES_OK)
    {
        std::cerr << "Error getting all documents: " << PQerrorMessage(conn_) << std::endl;
        PQclear(res);
        return {};
    }

    std::vector<Document> docs;
    int numRows = PQntuples(res);
    docs.reserve(numRows);

    for (int i = 0; i < numRows; ++i)
    {
        Document doc;
        doc.id = std::atoi(PQgetvalue(res, i, 0));
        doc.title = PQgetvalue(res, i, 1);
        doc.filePath = PQgetvalue(res, i, 2);
        doc.fileType = PQgetvalue(res, i, 3);
        doc.author = PQgetvalue(res, i, 4);
        doc.category = PQgetvalue(res, i, 5);
        doc.tags = PQgetvalue(res, i, 6);
        doc.fileSize = std::atoll(PQgetvalue(res, i, 7));
        doc.createdAt = PQgetvalue(res, i, 8);
        docs.push_back(doc);
    }

    PQclear(res);
    return docs;
}

bool DatabaseManager::saveSearchHistory(const std::string& query, int resultCount)
{
    if (!isConnected_ || !conn_)
    {
        return false;
    }

    const char* stmtName = "save_history";
    if (preparedStatements_.find(stmtName) == preparedStatements_.end())
    {
        const char* queryStr = "INSERT INTO search_history (query, result_count) VALUES ($1, $2);";
        PGresult* prepRes = PQprepare(conn_, stmtName, queryStr, 2, nullptr);
        if (PQresultStatus(prepRes) != PGRES_COMMAND_OK)
        {
            std::cerr << "Error preparing statement " << stmtName << ": " << PQerrorMessage(conn_) << std::endl;
            PQclear(prepRes);
            return false;
        }
        PQclear(prepRes);
        preparedStatements_.insert(stmtName);
    }

    std::string countStr = std::to_string(resultCount);
    const char* paramValues[2] = {
        query.c_str(),
        countStr.c_str()
    };

    PGresult* res = PQexecPrepared(conn_, stmtName, 2, paramValues, nullptr, nullptr, 0);

    if (PQresultStatus(res) != PGRES_COMMAND_OK)
    {
        std::cerr << "Error saving search history: " << PQerrorMessage(conn_) << std::endl;
        PQclear(res);
        return false;
    }

    PQclear(res);
    return true;
}

std::vector<int> DatabaseManager::filterByAuthor(const std::string& author)
{
    if (!isConnected_ || !conn_) return {};

    const char* stmtName = "filter_author";
    if (preparedStatements_.find(stmtName) == preparedStatements_.end())
    {
        const char* query = "SELECT document_id FROM documents WHERE author = $1;";
        PGresult* prepRes = PQprepare(conn_, stmtName, query, 1, nullptr);
        if (PQresultStatus(prepRes) != PGRES_COMMAND_OK)
        {
            std::cerr << "Error preparing statement " << stmtName << ": " << PQerrorMessage(conn_) << std::endl;
            PQclear(prepRes);
            return {};
        }
        PQclear(prepRes);
        preparedStatements_.insert(stmtName);
    }

    const char* paramValues[1] = { author.c_str() };
    PGresult* res = PQexecPrepared(conn_, stmtName, 1, paramValues, nullptr, nullptr, 0);

    if (PQresultStatus(res) != PGRES_TUPLES_OK)
    {
        std::cerr << "Error filtering by author: " << PQerrorMessage(conn_) << std::endl;
        PQclear(res);
        return {};
    }

    std::vector<int> docIds;
    int nRows = PQntuples(res);
    docIds.reserve(nRows);
    for (int i = 0; i < nRows; ++i)
    {
        docIds.push_back(std::atoi(PQgetvalue(res, i, 0)));
    }
    PQclear(res);
    return docIds;
}

std::vector<int> DatabaseManager::filterByCategory(const std::string& category)
{
    if (!isConnected_ || !conn_) return {};

    const char* stmtName = "filter_category";
    if (preparedStatements_.find(stmtName) == preparedStatements_.end())
    {
        const char* query = "SELECT document_id FROM documents WHERE category = $1;";
        PGresult* prepRes = PQprepare(conn_, stmtName, query, 1, nullptr);
        if (PQresultStatus(prepRes) != PGRES_COMMAND_OK)
        {
            std::cerr << "Error preparing statement " << stmtName << ": " << PQerrorMessage(conn_) << std::endl;
            PQclear(prepRes);
            return {};
        }
        PQclear(prepRes);
        preparedStatements_.insert(stmtName);
    }

    const char* paramValues[1] = { category.c_str() };
    PGresult* res = PQexecPrepared(conn_, stmtName, 1, paramValues, nullptr, nullptr, 0);

    if (PQresultStatus(res) != PGRES_TUPLES_OK)
    {
        std::cerr << "Error filtering by category: " << PQerrorMessage(conn_) << std::endl;
        PQclear(res);
        return {};
    }

    std::vector<int> docIds;
    int nRows = PQntuples(res);
    docIds.reserve(nRows);
    for (int i = 0; i < nRows; ++i)
    {
        docIds.push_back(std::atoi(PQgetvalue(res, i, 0)));
    }
    PQclear(res);
    return docIds;
}

std::vector<int> DatabaseManager::filterByTag(const std::string& tag)
{
    if (!isConnected_ || !conn_) return {};

    const char* stmtName = "filter_tag";
    if (preparedStatements_.find(stmtName) == preparedStatements_.end())
    {
        const char* query = "SELECT document_id FROM documents WHERE tags LIKE '%' || $1 || '%';";
        PGresult* prepRes = PQprepare(conn_, stmtName, query, 1, nullptr);
        if (PQresultStatus(prepRes) != PGRES_COMMAND_OK)
        {
            std::cerr << "Error preparing statement " << stmtName << ": " << PQerrorMessage(conn_) << std::endl;
            PQclear(prepRes);
            return {};
        }
        PQclear(prepRes);
        preparedStatements_.insert(stmtName);
    }

    const char* paramValues[1] = { tag.c_str() };
    PGresult* res = PQexecPrepared(conn_, stmtName, 1, paramValues, nullptr, nullptr, 0);

    if (PQresultStatus(res) != PGRES_TUPLES_OK)
    {
        std::cerr << "Error filtering by tag: " << PQerrorMessage(conn_) << std::endl;
        PQclear(res);
        return {};
    }

    std::vector<int> docIds;
    int nRows = PQntuples(res);
    docIds.reserve(nRows);
    for (int i = 0; i < nRows; ++i)
    {
        docIds.push_back(std::atoi(PQgetvalue(res, i, 0)));
    }
    PQclear(res);
    return docIds;
}

std::vector<int> DatabaseManager::filterByFileType(const std::string& fileType)
{
    if (!isConnected_ || !conn_) return {};

    const char* stmtName = "filter_type";
    if (preparedStatements_.find(stmtName) == preparedStatements_.end())
    {
        const char* query = "SELECT document_id FROM documents WHERE file_type = $1;";
        PGresult* prepRes = PQprepare(conn_, stmtName, query, 1, nullptr);
        if (PQresultStatus(prepRes) != PGRES_COMMAND_OK)
        {
            std::cerr << "Error preparing statement " << stmtName << ": " << PQerrorMessage(conn_) << std::endl;
            PQclear(prepRes);
            return {};
        }
        PQclear(prepRes);
        preparedStatements_.insert(stmtName);
    }

    const char* paramValues[1] = { fileType.c_str() };
    PGresult* res = PQexecPrepared(conn_, stmtName, 1, paramValues, nullptr, nullptr, 0);

    if (PQresultStatus(res) != PGRES_TUPLES_OK)
    {
        std::cerr << "Error filtering by file type: " << PQerrorMessage(conn_) << std::endl;
        PQclear(res);
        return {};
    }

    std::vector<int> docIds;
    int nRows = PQntuples(res);
    docIds.reserve(nRows);
    for (int i = 0; i < nRows; ++i)
    {
        docIds.push_back(std::atoi(PQgetvalue(res, i, 0)));
    }
    PQclear(res);
    return docIds;
}

std::vector<SearchHistoryEntry> DatabaseManager::getSearchHistory()
{
    if (!isConnected_ || !conn_) return {};

    const char* query = "SELECT query, TO_CHAR(searched_at, 'YYYY-MM-DD HH24:MI:SS'), result_count FROM search_history ORDER BY searched_at DESC;";
    PGresult* res = PQexec(conn_, query);

    if (PQresultStatus(res) != PGRES_TUPLES_OK)
    {
        std::cerr << "Error getting search history: " << PQerrorMessage(conn_) << std::endl;
        PQclear(res);
        return {};
    }

    std::vector<SearchHistoryEntry> history;
    int nRows = PQntuples(res);
    history.reserve(nRows);

    for (int i = 0; i < nRows; ++i)
    {
        SearchHistoryEntry entry;
        entry.query = PQgetvalue(res, i, 0);
        entry.searchedAt = PQgetvalue(res, i, 1);
        entry.resultCount = std::atoi(PQgetvalue(res, i, 2));
        history.push_back(entry);
    }

    PQclear(res);
    return history;
}

std::pair<int, double> DatabaseManager::getSearchStats()
{
    if (!isConnected_ || !conn_) return {0, 0.0};

    const char* query = "SELECT COUNT(*), COALESCE(AVG(result_count), 0.0) FROM search_history;";
    PGresult* res = PQexec(conn_, query);

    if (PQresultStatus(res) != PGRES_TUPLES_OK || PQntuples(res) == 0)
    {
        std::cerr << "Error getting search stats: " << PQerrorMessage(conn_) << std::endl;
        PQclear(res);
        return {0, 0.0};
    }

    int totalQueries = std::atoi(PQgetvalue(res, 0, 0));
    double avgResultCount = std::atof(PQgetvalue(res, 0, 1));

    PQclear(res);
    return {totalQueries, avgResultCount};
}

bool DatabaseManager::documentExistsByChecksum(const std::string& checksum)
{
    if (!isConnected_ || !conn_ || checksum.empty()) return false;

    const char* stmtName = "check_checksum";
    if (preparedStatements_.find(stmtName) == preparedStatements_.end())
    {
        const char* query = "SELECT 1 FROM documents WHERE checksum = $1 LIMIT 1;";
        PGresult* prepRes = PQprepare(conn_, stmtName, query, 1, nullptr);
        if (PQresultStatus(prepRes) != PGRES_COMMAND_OK)
        {
            std::cerr << "Error preparing statement " << stmtName << ": " << PQerrorMessage(conn_) << std::endl;
            PQclear(prepRes);
            return false;
        }
        PQclear(prepRes);
        preparedStatements_.insert(stmtName);
    }

    const char* paramValues[1] = { checksum.c_str() };
    PGresult* res = PQexecPrepared(conn_, stmtName, 1, paramValues, nullptr, nullptr, 0);

    bool exists = false;
    if (PQresultStatus(res) == PGRES_TUPLES_OK && PQntuples(res) > 0)
    {
        exists = true;
    }
    PQclear(res);
    return exists;
}