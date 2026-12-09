#pragma once

#include <string>

#include "database/Database.h"
#include "parser/IParser.h"

// Resolves document metadata, highest priority first:
//  1. sidecar file "<file>.meta.json": {"title","author","category","tags":[...]}
//  2. category = first sub-directory under the documents root (e.g. root/unix/x.txt -> "unix")
//  3. title/author extracted by the parser (Markdown front matter, DOCX/PDF properties, HTML <title>)
//  4. defaults: title = file name, author "Unknown", category "General"
// Throws std::runtime_error if a sidecar exists but is not valid JSON.
DocumentMeta resolveMetadata(const std::string& path, const std::string& root, const ParsedContent& parsed);

bool isSidecarPath(const std::string& path);
std::string sidecarPathFor(const std::string& path);
