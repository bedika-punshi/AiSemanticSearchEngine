#include "indexing/Scanner.h"

#include <filesystem>
#include <stdexcept>
#include <system_error>

#include "indexing/Metadata.h"
#include "parser/ParserRegistry.h"

namespace fs = std::filesystem;

namespace
{
long long mtimeOf(const fs::path& p, std::error_code& ec)
{
    const auto t = fs::last_write_time(p, ec);
    if (ec) return 0;
    return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count();
}

bool isHidden(const fs::path& p)
{
    const std::string name = p.filename().string();
    return !name.empty() && name[0] == '.';
}

bool isUnder(const fs::path& p, const fs::path& dir)
{
    auto pi = p.begin();
    for (auto di = dir.begin(); di != dir.end(); ++di, ++pi)
    {
        if (di->empty()) continue; // trailing separator
        if (pi == p.end() || *pi != *di) return false;
    }
    return true;
}
} // namespace

std::string normalizePath(const std::string& path)
{
    std::error_code ec;
    fs::path p = fs::absolute(fs::path(path), ec);
    if (ec) p = fs::path(path);
    return p.lexically_normal().string();
}

std::optional<ScannedFile> statFile(const std::string& path)
{
    std::error_code ec;
    const fs::path p(path);
    if (!fs::is_regular_file(p, ec)) return std::nullopt;
    ScannedFile f;
    f.path = normalizePath(path);
    f.size = static_cast<long long>(fs::file_size(p, ec));
    if (!ec) f.mtimeNs = mtimeOf(p, ec);
    if (ec) return std::nullopt;
    const fs::path sidecar(sidecarPathFor(path));
    if (fs::exists(sidecar, ec))
    {
        const long long sm = mtimeOf(sidecar, ec);
        if (!ec && sm > f.mtimeNs) f.mtimeNs = sm;
    }
    return f;
}

ScanResult scanDirectory(const std::string& root, const ParserRegistry& registry,
                         const std::vector<std::string>& excludeDirs)
{
    const fs::path rootPath(normalizePath(root));
    std::error_code ec;
    if (!fs::is_directory(rootPath, ec)) throw std::runtime_error("documents directory not found: " + root);

    std::vector<fs::path> excludes;
    for (const auto& d : excludeDirs) excludes.emplace_back(normalizePath(d));

    ScanResult out;
    fs::recursive_directory_iterator it(rootPath, fs::directory_options::skip_permission_denied, ec);
    if (ec) throw std::runtime_error("cannot read " + root + ": " + ec.message());

    for (const fs::recursive_directory_iterator end; it != end; it.increment(ec))
    {
        if (ec)
        {
            out.errors.push_back(ec.message());
            ec.clear();
            continue;
        }
        const fs::path& p = it->path();
        bool excluded = isHidden(p);
        for (const auto& d : excludes) excluded = excluded || isUnder(p, d);
        if (excluded)
        {
            if (it->is_directory(ec)) it.disable_recursion_pending();
            continue;
        }
        if (!it->is_regular_file(ec)) continue; // directories, sockets, broken links
        const std::string path = p.lexically_normal().string();
        if (isSidecarPath(path)) continue;
        if (!registry.isSupported(path))
        {
            ++out.unsupported;
            continue;
        }

        auto f = statFile(path);
        if (!f)
        {
            out.errors.push_back(path + ": vanished during the scan");
            continue;
        }
        out.files.push_back(std::move(*f));
    }
    return out;
}

IndexPlan planIncremental(const std::vector<ScannedFile>& files,
                          const std::unordered_map<std::string, FileState>& known,
                          const std::unordered_set<std::string>& excluded, bool full, bool allowDeletes)
{
    IndexPlan plan;
    std::unordered_set<std::string> onDisk;
    onDisk.reserve(files.size());
    for (const auto& f : files)
    {
        onDisk.insert(f.path);
        if (excluded.count(f.path))
        {
            ++plan.excluded;
            continue;
        }
        FileTask task{f.path, f.size, f.mtimeNs, std::nullopt};
        if (auto it = known.find(f.path); it != known.end())
        {
            if (!full && it->second.size == f.size && it->second.mtimeNs == f.mtimeNs)
            {
                ++plan.unchanged;
                continue;
            }
            task.previous = it->second;
        }
        plan.tasks.push_back(std::move(task));
    }
    if (allowDeletes)
    {
        for (const auto& [path, state] : known)
            if (!onDisk.count(path)) plan.deletions.push_back(path);
    }
    return plan;
}
