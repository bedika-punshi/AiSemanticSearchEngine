#pragma once

#include <string>
#include <vector>
#include <optional>
#include <set>
#include "models/Document.h"

// Forward declaration of PGconn to avoid exposing libpq headers to client code
struct pg_conn;
typedef struct pg_conn PGconn;

struct SearchHistoryEntry
{
    std::string query;
    std::string searchedAt;
    int resultCount;
};

class DatabaseManager
{
public:
    DatabaseManager();
    ~DatabaseManager();

    // Connects to the database. Loads credentials from database.conf.
    bool connect(const std::string& configPath = "database.conf");

    // Disconnects from the database.
    bool disconnect();

    // Checks if connected to the database.
    bool isConnected() const { return isConnected_; }

    // Creates the documents and search_history tables.
    bool createTables();

    // Inserts a new document. Returns true on success.
    bool insertDocument(const Document& doc);

    // Updates an existing document. Returns true on success.
    bool updateDocument(const Document& doc);

    // Deletes a document by ID. Returns true on success.
    bool deleteDocument(int documentId);

    // Retrieves a single document by its document_id.
    std::optional<Document> getDocument(int documentId);

    // Retrieves all documents from the database.
    std::vector<Document> getAllDocuments();

    // Saves a query execution to the search history table.
    bool saveSearchHistory(const std::string& query, int resultCount);

    // Metadata filtering methods returning lists of document IDs.
    std::vector<int> filterByAuthor(const std::string& author);
    std::vector<int> filterByCategory(const std::string& category);
    std::vector<int> filterByTag(const std::string& tag);
    std::vector<int> filterByFileType(const std::string& fileType);

    // Retrieves query search history entries.
    std::vector<SearchHistoryEntry> getSearchHistory();

    // Retrieves search history stats (total queries, avg result count).
    std::pair<int, double> getSearchStats();

    // Checks if a document checksum already exists in the database.
    bool documentExistsByChecksum(const std::string& checksum);

private:
    PGconn* conn_ = nullptr;
    bool isConnected_ = false;
    std::set<std::string> preparedStatements_; // Track statements prepared in the current session

    // Parses the credential file and builds the connection string.
    std::string parseConfigFile(const std::string& configPath);
};