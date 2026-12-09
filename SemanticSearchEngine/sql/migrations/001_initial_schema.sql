-- 001: chunk-based schema with incremental-indexing state.
-- Applied by the server at start-up (see Database::migrate); each file runs in one transaction.

-- Keep data from the pre-migration schema instead of dropping it.
DO $$
BEGIN
    IF EXISTS (SELECT 1 FROM information_schema.columns
               WHERE table_schema = current_schema() AND table_name = 'documents' AND column_name = 'document_id') THEN
        ALTER TABLE documents RENAME TO documents_legacy;
    END IF;
END $$;

CREATE TABLE IF NOT EXISTS documents (
    id            BIGSERIAL PRIMARY KEY,
    file_path     TEXT        NOT NULL UNIQUE,
    title         TEXT        NOT NULL,
    file_type     TEXT        NOT NULL,
    author        TEXT        NOT NULL DEFAULT 'Unknown',
    category      TEXT        NOT NULL DEFAULT 'General',
    tags          TEXT[]      NOT NULL DEFAULT '{}',
    file_size     BIGINT      NOT NULL,
    mtime_ns      BIGINT      NOT NULL,          -- exact file mtime, used for change detection
    modified_at   TIMESTAMPTZ NOT NULL,          -- same instant, for display and recency ranking
    content_hash  CHAR(64)    NOT NULL,          -- SHA-256 of the file bytes (hex)
    chunk_count   INTEGER     NOT NULL DEFAULT 0,
    indexed_at    TIMESTAMPTZ NOT NULL DEFAULT now()
);

-- Metadata filters are case-insensitive; tags/file_type are stored lower-case.
CREATE INDEX IF NOT EXISTS idx_documents_author_lower   ON documents (lower(author));
CREATE INDEX IF NOT EXISTS idx_documents_category_lower ON documents (lower(category));
CREATE INDEX IF NOT EXISTS idx_documents_file_type      ON documents (file_type);
CREATE INDEX IF NOT EXISTS idx_documents_content_hash   ON documents (content_hash);
CREATE INDEX IF NOT EXISTS idx_documents_modified_at    ON documents (modified_at DESC);
CREATE INDEX IF NOT EXISTS idx_documents_tags           ON documents USING GIN (tags);

CREATE TABLE IF NOT EXISTS chunks (
    id           BIGSERIAL PRIMARY KEY,                 -- also the FAISS vector id
    document_id  BIGINT  NOT NULL REFERENCES documents (id) ON DELETE CASCADE,
    chunk_index  INTEGER NOT NULL,
    content      TEXT    NOT NULL,
    token_count  INTEGER NOT NULL,
    embedding    BYTEA   NOT NULL,                      -- float32 little-endian; lets the index be rebuilt
    tsv          TSVECTOR GENERATED ALWAYS AS (to_tsvector('english', content)) STORED,
    UNIQUE (document_id, chunk_index)
);
CREATE INDEX IF NOT EXISTS idx_chunks_tsv ON chunks USING GIN (tsv);
-- (document_id) is covered by the UNIQUE (document_id, chunk_index) index.

CREATE TABLE IF NOT EXISTS search_history (
    id           SERIAL PRIMARY KEY,
    query        TEXT,
    searched_at  TIMESTAMP DEFAULT CURRENT_TIMESTAMP,
    result_count INTEGER
);
ALTER TABLE search_history ADD COLUMN IF NOT EXISTS latency_ms REAL;
CREATE INDEX IF NOT EXISTS idx_search_history_searched_at ON search_history (searched_at DESC);

-- Files removed through DELETE /documents/{id}; the scanner skips them until re-uploaded.
CREATE TABLE IF NOT EXISTS excluded_paths (
    file_path   TEXT PRIMARY KEY,
    excluded_at TIMESTAMPTZ NOT NULL DEFAULT now()
);

-- Incremented in the same transaction as every change to chunks; the saved vector
-- index stores the generation it reflects so stale/corrupt files are detected.
CREATE TABLE IF NOT EXISTS index_state (
    id         INTEGER PRIMARY KEY CHECK (id = 1),
    generation BIGINT  NOT NULL
);
INSERT INTO index_state (id, generation) VALUES (1, 0) ON CONFLICT (id) DO NOTHING;
