# AI-Powered Semantic Search Engine (C++)

A high-performance semantic document search engine built in Modern C++.

## Features

- Semantic search using AI embeddings
- FAISS vector search
- PostgreSQL metadata storage
- PDF, DOCX, TXT, Markdown support
- REST API
- Multithreaded indexing
- LRU Cache
- Trie-based autocomplete
- Docker support

## Tech Stack

- C++17
- CMake
- ONNX Runtime
- FAISS
- PostgreSQL
- Crow
- Docker

## Build

```bash
mkdir build
cd build
cmake ..
make
./search_engine
```