#pragma once

#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "database/Database.h"
#include "indexing/IndexingPipeline.h"

class ParserRegistry;

struct ScannedFile
{
    std::string path; // absolute, lexically normalised
    long long size = 0;
    long long mtimeNs = 0; // max(file mtime, sidecar mtime) so metadata edits are noticed
};

struct ScanResult
{
    std::vector<ScannedFile> files;
    long long unsupported = 0;       // regular files with no parser
    std::vector<std::string> errors; // directories/files that could not be read
};

// Recursively lists indexable files under `root`. Skips hidden entries (".name"),
// "*.meta.json" sidecars, files without a registered parser and anything under
// `excludeDirs` (e.g. the index directory if it lives inside the documents root).
// Throws std::runtime_error if `root` is not a readable directory.
ScanResult scanDirectory(const std::string& root, const ParserRegistry& registry,
                         const std::vector<std::string>& excludeDirs = {});

// Stats one file the same way scanDirectory does (sidecar-aware mtime).
// std::nullopt if it is not a regular file.
std::optional<ScannedFile> statFile(const std::string& path);

// Absolute, lexically normalised path; the form used as the documents.file_path key.
std::string normalizePath(const std::string& path);

struct IndexPlan
{
    std::vector<FileTask> tasks;        // new or (possibly) changed files
    std::vector<std::string> deletions; // indexed paths no longer on disk
    long long unchanged = 0;            // same size and mtime as recorded
    long long excluded = 0;             // deleted through the API, not re-added by scans
};

// Pure planning step of an incremental run.
//  - not indexed            -> task (previous = none)
//  - size or mtime differs  -> task (previous = recorded state; the worker compares
//                              SHA-256 and only re-embeds if the bytes changed)
//  - same size and mtime    -> unchanged, unless `full` (then re-verified by hash)
//  - indexed but not found  -> deletion, unless `allowDeletes` is false (scan had
//                              errors, so absence does not prove deletion)
IndexPlan planIncremental(const std::vector<ScannedFile>& files,
                          const std::unordered_map<std::string, FileState>& known,
                          const std::unordered_set<std::string>& excluded, bool full, bool allowDeletes);
