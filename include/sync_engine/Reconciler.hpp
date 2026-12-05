#pragma once

#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace sync_engine {

enum class EntryType {
    RegularFile,
    Directory
};

struct FileMetadata {
    EntryType type = EntryType::RegularFile;
    std::string hash;     // Content digest (e.g., SHA-256) for files; empty for directories
    std::uint64_t size = 0;
    std::string serverId;

    bool operator==(const FileMetadata& other) const {
        auto trimSpace=[](const std::string &str)->std::string{
            int offset=str.find(' ');
            if(offset==std::string::npos){
                return str;
            }else{
                return str.substr(0,offset);
            }
        };
        return type == other.type && trimSpace(hash) == trimSpace(other.hash) && size == other.size;
    }
    bool operator!=(const FileMetadata& other) const {
        return !(*this == other);
    }
};

struct Manifest {
    std::string version;  // Empty for local scans; snapshot/version ID for server
    // Sorted map of normalized relative paths ("src/app.cpp", "src/utils") -> metadata
    // Directory paths must NOT have a trailing '/'.
    std::map<std::string, FileMetadata> files;
};

struct ReconciliationPlan {
    std::vector<std::string> to_delete;  // In target only, or old type during a type flip
    std::vector<std::string> to_create;  // In source only, or new type during a type flip
    std::vector<std::string> to_update;  // In both with same type, different metadata/hash
    std::vector<std::string> to_keep;    // In both, identical
};

inline void validate_relative_path(const std::string& path) {
    if (path.empty() || path.front() == '/' || path.back() == '/' ||
        path.find('\\') != std::string::npos) {
        throw std::invalid_argument("Invalid normalized relative path: " + path);
    }

    std::size_t start = 0;
    while (start <= path.size()) {
        std::size_t slash = path.find('/', start);
        std::string segment = (slash == std::string::npos)
                                  ? path.substr(start)
                                  : path.substr(start, slash - start);
        if (segment.empty() || segment == "." || segment == "..") {
            throw std::invalid_argument("Invalid path segment in: " + path);
        }
        if (slash == std::string::npos) {
            break;
        }
        start = slash + 1;
    }
}

// Pure O(N + M) diff over two sorted manifests.
// Resulting vectors preserve lexicographical order:
//   - Forward iteration  (begin -> end)  is parent-before-child (top-down).
//   - Reverse iteration  (rbegin -> rend) is child-before-parent (bottom-up).
inline ReconciliationPlan compute_plan(const Manifest& source, const Manifest& target) {
    ReconciliationPlan plan;

    auto src_it = source.files.begin();
    auto tgt_it = target.files.begin();

    while (src_it != source.files.end() && tgt_it != target.files.end()) {
        validate_relative_path(src_it->first);
        validate_relative_path(tgt_it->first);

        if (src_it->first < tgt_it->first) {
            plan.to_create.push_back(src_it->first);
            ++src_it;
        } else if (tgt_it->first < src_it->first) {
            plan.to_delete.push_back(tgt_it->first);
            ++tgt_it;
        } else {
            if (src_it->second.type != tgt_it->second.type) {
                // Type flip (RegularFile <-> Directory): delete old entry, then create new one.
                plan.to_delete.push_back(tgt_it->first);
                plan.to_create.push_back(src_it->first);
            } else if (src_it->second != tgt_it->second) {
                plan.to_update.push_back(src_it->first);
            } else {
                plan.to_keep.push_back(src_it->first);
            }
            ++src_it;
            ++tgt_it;
        }
    }

    for (; src_it != source.files.end(); ++src_it) {
        validate_relative_path(src_it->first);
        plan.to_create.push_back(src_it->first);
    }
    for (; tgt_it != target.files.end(); ++tgt_it) {
        validate_relative_path(tgt_it->first);
        plan.to_delete.push_back(tgt_it->first);
    }

    return plan;
}

}  // namespace sync_engine
