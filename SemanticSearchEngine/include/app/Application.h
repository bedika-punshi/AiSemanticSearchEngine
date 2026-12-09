#pragma once

#include <memory>
#include <string>

#include "chunking/Chunker.h"
#include "config/Config.h"
#include "database/Database.h"
#include "embedding/EmbeddingGenerator.h"
#include "indexing/IndexManager.h"
#include "indexing/IndexStore.h"
#include "indexing/VectorIndex.h"
#include "parser/DocumentParser.h"
#include "parser/ParserRegistry.h"
#include "search/Autocomplete.h"
#include "search/SearchService.h"

// Everything the server and the CLI commands share, built from one Config.
// Construction order matters (members reference earlier members), so they are
// declared in dependency order.
class Application
{
public:
    // Connects to PostgreSQL, applies migrations, loads the model, and loads the
    // FAISS file (or rebuilds it from PostgreSQL if missing, corrupt or stale).
    explicit Application(Config config);
    ~Application();

    const Config& config() const { return config_; }
    Database& db() { return *db_; }
    const ParserRegistry& registry() const { return registry_; }
    const DocumentParser& parser() const { return *parser_; }
    const EmbeddingGenerator& embedder() const { return embedder_; }
    VectorIndex& index() { return *index_; }
    IndexManager& indexer() { return *manager_; }
    const SearchService& search() const { return *search_; }
    Autocomplete& autocomplete() { return *autocomplete_; }
    const IndexLoadReport& indexLoadReport() const { return loadReport_; }

    std::string documentsRoot() const;
    std::string indexPath() const;
    VectorIndexOptions vectorIndexOptions() const;

private:
    Config config_;
    std::unique_ptr<Database> db_;
    ParserRegistry registry_;
    std::unique_ptr<DocumentParser> parser_;
    EmbeddingGenerator embedder_;
    std::unique_ptr<Chunker> chunker_;
    IndexLoadReport loadReport_;
    std::unique_ptr<VectorIndex> index_;
    std::unique_ptr<IndexManager> manager_;
    std::unique_ptr<SearchService> search_;
    std::unique_ptr<Autocomplete> autocomplete_;
};
