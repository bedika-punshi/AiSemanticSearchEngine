# AI Semantic Search Engine

A document search engine written in C++17 that finds documents by meaning, not just exact keywords. It turns text into embeddings with a MiniLM model, searches them with FAISS, and serves results through a REST API and a React frontend.

## Features

- **Semantic search:** 384-dimensional embeddings generated locally with ONNX Runtime
- **Vector search:** FAISS inner-product index on normalized vectors (cosine similarity)
- **Own tokenizer:** WordPiece-style tokenization written in C++
- **Metadata filters:** queries such as `machine learning type:txt`
- **PostgreSQL:** stores document metadata and search history (optional)
- **REST API:** built with Crow, multithreaded request handling
- **Frontend:** search, documents, history and dashboard views

## How it works

```mermaid
flowchart LR
    D[Text documents] --> E[Tokenizer + ONNX model]
    E --> F[(FAISS index)]
    D --> P[(PostgreSQL)]
    UI[React frontend] --> API[Crow REST API]
    API --> E
    API --> F
    API --> P
```

At startup the engine reads the `.txt` files, embeds each one and builds the index. A search embeds the query, finds the closest documents, applies any filters and returns the top 5.

## Tech stack

C++17, CMake, ONNX Runtime, FAISS, PostgreSQL, Crow, React, Vite

## Setup (macOS)

```bash
brew install cmake onnxruntime faiss libpq crow asio postgresql@16
```

Optional, for metadata and history:

```bash
brew services start postgresql@16
$(brew --prefix postgresql@16)/bin/createuser -s postgres
$(brew --prefix postgresql@16)/bin/createdb semantic_search
```

Connection settings are in `database.conf`. Without a database, semantic search still works.

## Run

Backend (http://localhost:8080):

```bash
cd SemanticSearchEngine
mkdir build && cd build
cmake ..
make
./search_engine
```

Frontend (http://localhost:5173), in a second terminal:

```bash
cd frontend
npm install
npm run dev
```

Add your own `.txt` files to `SemanticSearchEngine/data/documents` and restart the backend.

## API

| Method | Endpoint | Purpose |
|---|---|---|
| GET | `/health` | Service status |
| GET | `/search?q=<query>` | Search documents |
| GET | `/documents` | List documents |
| GET | `/documents/<id>` | Document details |
| GET | `/history` | Search history (needs PostgreSQL) |
| GET | `/stats` | Usage statistics |

## Limitations

- Only `.txt` files are indexed
- Only the first 256 tokens of each document are embedded
- The index is rebuilt on every startup
- Author, category and tags are set to default values, so only the `type` filter is useful
- Filters are applied after the vector search, so some matches can be missed

## Future work

- PDF, DOCX and Markdown parsing
- Split long documents into chunks
- Extract real metadata
- Incremental indexing
- Docker support
