#pragma once

#include "Reconciler.hpp"
#include "StorageInterfaces.hpp"

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace sync_engine {

struct CommandResult {
    ReconciliationPlan plan;
    std::string resulting_version;
    bool applied = false;
};

class ICommand {
public:
    virtual ~ICommand() = default;
    virtual CommandResult execute() = 0;
};

// -----------------------------------------------------------------------------
// RevertCommand: Server (specific version) -> Local directory
// -----------------------------------------------------------------------------
class RevertCommand final : public ICommand {
public:
    struct Options {
        std::string local_dir;
        std::string remote_dir_id;
        std::string target_version;
        bool dry_run = false;
    };

    RevertCommand(ILocalFileSystem& local_fs,
                  IRemoteServer& server,
                  Options options)
        : local_fs_(local_fs), server_(server), options_(std::move(options)) {}

    CommandResult execute() override {
        const Manifest server_manifest =
            server_.fetch_manifest(options_.remote_dir_id, options_.target_version);
        const Manifest local_manifest =
            local_fs_.scan_directory(options_.local_dir);

        // Server is Source of Truth; Local is Target.
        ReconciliationPlan plan = compute_plan(server_manifest, local_manifest);

        CommandResult result{plan, server_manifest.version, false};
        if (options_.dry_run) {
            return result;
        }

        if (plan.to_create.empty() && plan.to_update.empty() && plan.to_delete.empty()) {
            result.applied = true;
            return result;
        }

        struct StagedTransfer {
            std::string rel_path;
            std::string staged_path;
        };
        std::vector<StagedTransfer> staged_files;
        staged_files.reserve(plan.to_create.size() + plan.to_update.size());

        try {
            auto stage_regular_file = [&](const std::string& rel_path) {
                const auto& expected_meta = server_manifest.files.at(rel_path);
                if (expected_meta.type != EntryType::RegularFile) {
                    return;
                }
                const std::string staging_path =
                    local_fs_.make_staging_path(options_.local_dir, rel_path);

                server_.download_file(options_.remote_dir_id,
                                      expected_meta.serverId,
                                      rel_path,
                                      staging_path);

                if (!local_fs_.verify_file(staging_path, expected_meta)) {
                    throw std::runtime_error("Hash verification failed for: " + rel_path);
                }
                staged_files.push_back({rel_path, staging_path});
            };

            // Phase 1: Stage & verify all downloads/updates before mutating local_dir.
            for (const auto& path : plan.to_create) {
                stage_regular_file(path);
            }
            for (const auto& path : plan.to_update) {
                stage_regular_file(path);
            }

            // Phase 2: Delete bottom-up (children before parent dirs; clears type-flip paths).
            for (auto it = plan.to_delete.rbegin(); it != plan.to_delete.rend(); ++it) {
                const EntryType type = local_manifest.files.at(*it).type;
                local_fs_.delete_entry(options_.local_dir, *it, type);
            }

            // Phase 3: Create directories top-down (parents before children).
            for (const auto& path : plan.to_create) {
                if (server_manifest.files.at(path).type == EntryType::Directory) {
                    local_fs_.create_directory(options_.local_dir, path);
                }
            }

            // Phase 4: Move staged regular files into place atomically.
            for (const auto& item : staged_files) {
                local_fs_.move_into_place(item.staged_path, options_.local_dir, item.rel_path);
            }

            // Entries in plan.to_keep are intentionally untouched.
            local_fs_.cleanup_staging(options_.local_dir);
            result.applied = true;
            return result;
        } catch (...) {
            local_fs_.cleanup_staging(options_.local_dir);
            throw;
        }
    }

private:
    ILocalFileSystem& local_fs_;
    IRemoteServer& server_;
    Options options_;
};

// -----------------------------------------------------------------------------
// SyncDirectoryCommand: Local directory -> Server directory (forced update)
// -----------------------------------------------------------------------------
class SyncDirectoryCommand final : public ICommand {
public:
    struct Options {
        std::string local_dir;
        std::string remote_dir_id;
        bool force = true;
        bool dry_run = false;
        std::string target_version = "latest";
    };

    SyncDirectoryCommand(ILocalFileSystem& local_fs,
                         IRemoteServer& server,
                         Options options)
        : local_fs_(local_fs), server_(server), options_(std::move(options)) {}

    CommandResult execute() override {
        const Manifest local_manifest =
            local_fs_.scan_directory(options_.local_dir);
        const Manifest server_manifest =
            server_.fetch_manifest(options_.remote_dir_id, options_.target_version);

        // Local is Source of Truth; Server is Target.
        ReconciliationPlan plan = compute_plan(local_manifest, server_manifest);

        CommandResult result{plan, server_manifest.version, false};
        if (options_.dry_run) {
            return result;
        }

        if (plan.to_create.empty() && plan.to_update.empty() && plan.to_delete.empty()) {
            result.applied = true;
            return result;
        }

        const std::string session_id = server_.begin_sync(
            options_.remote_dir_id, server_manifest.version, options_.force);

        try {
            // Phase 1: Delete bottom-up (children before parent dirs; clears type-flip paths).
            for (auto it = plan.to_delete.rbegin(); it != plan.to_delete.rend(); ++it) {
                const auto& meta = server_manifest.files.at(*it);
                server_.delete_entry(options_.remote_dir_id, session_id, *it, meta.type, meta.serverId);
            }

            // Phase 2: Create top-down (parent directories before child files).
            for (const auto& path : plan.to_create) {
                const auto& meta = local_manifest.files.at(path);
                if (meta.type == EntryType::Directory) {
                    server_.create_directory(options_.remote_dir_id, session_id, path, meta);
                } else {
                    server_.upload_file(options_.remote_dir_id,
                                        session_id,
                                        path,
                                        local_fs_.resolve_path(options_.local_dir, path),
                                        meta);
                }
            }

            // Phase 3: Update modified entries.
            for (const auto& path : plan.to_update) {
                const auto& meta = local_manifest.files.at(path);
                if (meta.type == EntryType::Directory) {
                    server_.update_directory(options_.remote_dir_id, session_id, path, meta);
                } else {
                    server_.update_file(options_.remote_dir_id,
                                        session_id,
                                        path,
                                        local_fs_.resolve_path(options_.local_dir, path),
                                        meta);
                }
            }

            // Entries in plan.to_keep are intentionally untouched.
            result.resulting_version = server_.commit_sync(
                options_.remote_dir_id, session_id, local_manifest);
            result.applied = true;
            return result;
        } catch (...) {
            server_.abort_sync(options_.remote_dir_id, session_id);
            throw;
        }
    }

private:
    ILocalFileSystem& local_fs_;
    IRemoteServer& server_;
    Options options_;
};

}  // namespace sync_engine
