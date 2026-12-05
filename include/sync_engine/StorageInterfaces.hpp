#pragma once

#include "Reconciler.hpp"

#include <string>

namespace sync_engine {

class ILocalFileSystem {
public:
    virtual ~ILocalFileSystem() = default;

    // Walk local_dir (skipping internal metadata like .sync-staging/),
    // return normalized relative paths for both RegularFile and Directory entries.
    virtual Manifest scan_directory(const std::string& local_dir) = 0;

    // Resolve a normalized relative path to an OS-specific path on disk.
    virtual std::string resolve_path(const std::string& local_dir,
                                     const std::string& rel_path) const = 0;

    // Return a temporary staging path on the SAME filesystem as local_dir
    // (e.g., <local_dir>/.sync-staging/<unique_id>) for atomic rename.
    virtual std::string make_staging_path(const std::string& local_dir,
                                          const std::string& rel_path) = 0;

    // Verify a staged regular file matches expected hash and size.
    virtual bool verify_file(const std::string& file_path,
                             const FileMetadata& expected) const = 0;

    // Create a directory inside local_dir (idempotent if it already exists).
    virtual void create_directory(const std::string& local_dir,
                                  const std::string& rel_path) = 0;

    // Atomically move a staged regular file into its final location (creating parent dirs if needed).
    virtual void move_into_place(const std::string& staged_path,
                                 const std::string& local_dir,
                                 const std::string& rel_path) = 0;

    // Delete a single file or an empty directory from local_dir.
    virtual void delete_entry(const std::string& local_dir,
                              const std::string& rel_path,
                              EntryType type) = 0;

    // Remove temporary staging directory/files. Must not throw.
    virtual void cleanup_staging(const std::string& local_dir) noexcept = 0;
};

class IRemoteServer {
public:
    virtual ~IRemoteServer() = default;

    // Fetch manifest for a specific version, or pass "latest" for current server state.
    virtual Manifest fetch_manifest(const std::string& remote_dir_id,
                                    const std::string& version) = 0;

    // Download a remote regular file at a specific version to dest_local_path.
    virtual void download_file(const std::string& remote_dir_id,
                               const std::string& version,
                               const std::string& rel_path,
                               const std::string& dest_local_path) = 0;

    // Create a directory entry on the server.
    virtual void create_directory(const std::string& remote_dir_id,
                                  const std::string& session_id,
                                  const std::string& rel_path,
                                  const FileMetadata& metadata) = 0;

    // Upload a brand-new regular file to the server.
    virtual void upload_file(const std::string& remote_dir_id,
                             const std::string& session_id,
                             const std::string& rel_path,
                             const std::string& src_local_path,
                             const FileMetadata& metadata) = 0;

    // Overwrite an existing regular file on the server.
    // Defaults to upload_file() if your backend treats create & update identically (PUT).
    virtual void update_file(const std::string& remote_dir_id,
                             const std::string& session_id,
                             const std::string& rel_path,
                             const std::string& src_local_path,
                             const FileMetadata& metadata) {
        upload_file(remote_dir_id, session_id, rel_path, src_local_path, metadata);
    }

    // Optional hook if your system tracks mutable directory metadata (e.g., permissions).
    virtual void update_directory(const std::string& /*remote_dir_id*/,
                                  const std::string& /*session_id*/,
                                  const std::string& /*rel_path*/,
                                  const FileMetadata& /*metadata*/) {}

    // Delete a single file or empty directory on the server.
    virtual void delete_entry(const std::string& remote_dir_id,
                              const std::string& session_id,
                              const std::string& rel_path,
                              EntryType type,
                              const std::string& commit_id = "") = 0;

    // Optional transactional hooks for atomic server version commits.
    virtual std::string begin_sync(const std::string& /*remote_dir_id*/,
                                   const std::string& /*base_version*/,
                                   bool /*force*/) {
        return {};
    }

    virtual std::string commit_sync(const std::string& /*remote_dir_id*/,
                                    const std::string& /*session_id*/,
                                    const Manifest& /*new_manifest*/) {
        return {};
    }

    virtual void abort_sync(const std::string& /*remote_dir_id*/,
                            const std::string& /*session_id*/) noexcept {}
};

}  // namespace sync_engine
