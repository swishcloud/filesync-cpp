#pragma once

#include "sync_engine/DirectoryCommands.hpp"
#include "filesync/filesync.h"
#include "common.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include "filesync/webapi.h"

namespace filesync {

class LocalFileSystemAdapter final : public sync_engine::ILocalFileSystem {
public:
    sync_engine::Manifest scan_directory(const std::string& local_dir) override {
        sync_engine::Manifest manifest;
        namespace fs = std::filesystem;
        fs::path root(local_dir);
        if (!fs::exists(root)) {
            return manifest;
        }

        std::error_code ec;
        for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
             it != end; it.increment(ec)) {
            if (ec) {
                continue;
            }
            const fs::path rel = fs::relative(it->path(), root, ec);
            if (ec || rel.empty()) {
                continue;
            }
            const std::string rel_str = rel.generic_string();
            if (rel_str == ".sync-staging" || rel_str.rfind(".sync-staging/", 0) == 0) {
                if (it->is_directory(ec)) {
                    it.disable_recursion_pending();
                }
                continue;
            }

            if (it->is_directory(ec)) {
                manifest.files[rel_str] = {sync_engine::EntryType::Directory, "", 0};
            } else if (it->is_regular_file(ec)) {
                const auto size = it->file_size(ec);
                const std::string md5 = common::file_md5(it->path().string().c_str());
                manifest.files[rel_str] = {sync_engine::EntryType::RegularFile, md5, ec ? 0 : size};
            }
        }
        return manifest;
    }

    std::string resolve_path(const std::string& local_dir,
                             const std::string& rel_path) const override {
        return (std::filesystem::path(local_dir) / rel_path).string();
    }

    std::string make_staging_path(const std::string& local_dir,
                                  const std::string& /*rel_path*/) override {
        namespace fs = std::filesystem;
        fs::path staging_dir = fs::path(local_dir) / ".sync-staging";
        fs::create_directories(staging_dir);
        const auto id = next_stage_id_.fetch_add(1, std::memory_order_relaxed);
        return (staging_dir / ("item_" + std::to_string(id))).string();
    }

    bool verify_file(const std::string& file_path,
                     const sync_engine::FileMetadata& expected) const override {
        namespace fs = std::filesystem;
        std::error_code ec;
        if (!fs::exists(file_path, ec)) {
            return false;
        }
        if (expected.size > 0 && fs::file_size(file_path, ec) != expected.size) {
            return false;
        }
        if (!expected.hash.empty()) {
            const std::string actual_md5 = common::file_md5(file_path.c_str());
            if (!filesync::compare_md5(actual_md5.c_str(), expected.hash.c_str())) {
                return false;
            }
        }
        return true;
    }

    void create_directory(const std::string& local_dir,
                          const std::string& rel_path) override {
        std::filesystem::create_directories(std::filesystem::path(local_dir) / rel_path);
    }

    void move_into_place(const std::string& staged_path,
                         const std::string& local_dir,
                         const std::string& rel_path) override {
        namespace fs = std::filesystem;
        fs::path dest = fs::path(local_dir) / rel_path;
        if (dest.has_parent_path()) {
            fs::create_directories(dest.parent_path());
        }
        fs::rename(staged_path, dest);
    }

    void delete_entry(const std::string& local_dir,
                      const std::string& rel_path,
                      sync_engine::EntryType /*type*/) override {
        std::filesystem::remove(std::filesystem::path(local_dir) / rel_path);
    }

    void cleanup_staging(const std::string& local_dir) noexcept override {
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::path(local_dir) / ".sync-staging", ec);
    }

private:
    std::atomic<uint64_t> next_stage_id_{0};
};

class RemoteServerAdapter final : public sync_engine::IRemoteServer {
public:
    explicit RemoteServerAdapter(filesync::CONFIG& cfg,const std::string&account)
        : cfg(cfg),
          account(account),
          committer(std::make_unique<filesync::ChangeCommitter>(cfg.server_ip, cfg.server_port, *logger)) {}

    sync_engine::Manifest fetch_manifest(const std::string& remote_dir_id,
                                         const std::string& version) override {
        sync_engine::Manifest manifest;
        manifest.version = version;
        std::string commit_id,max_commit_id;
        splitVersion(version,commit_id,max_commit_id);
        std::string err = filesync::FileSync::get_server_files(cfg,account,
            remote_dir_id,commit_id,max_commit_id,
            [&](filesync::ServerFile& file) {
                std::string rel = common::get_relative_path(remote_dir_id, file.path);
                while (!rel.empty() && rel.front() == '/') {
                    rel.erase(rel.begin());
                }
                while (!rel.empty() && rel.back() == '/') {
                    rel.pop_back();
                }
                if (rel.empty()) {
                    return;
                }
                if (file.is_directory) {
                    manifest.files[rel] = {sync_engine::EntryType::Directory, "", 0};
                } else {
                    manifest.files[rel] = {sync_engine::EntryType::RegularFile, file.md5, file.size,file.commit_id};
                }
            });
        if (!err.empty()) {
            throw std::runtime_error("Failed to fetch remote manifest: " + err);
        }
        return manifest;
    }

    void download_file(const std::string& remote_dir_id,
                       const std::string& version,
                       const std::string& rel_path,
                       const std::string& dest_local_path) override {
        const std::string server_path = join_remote(remote_dir_id, rel_path);
        const std::string& commit_id = version;
        const auto parent = std::filesystem::path(dest_local_path).parent_path();
        if (!parent.empty()) {
            std::filesystem::create_directories(parent);
        }
        const std::string token = get_token();
        WebAPI api(cfg.server_ip, common::string_format("%d", cfg.server_port), token, "");
        filesync::ServerFile sf;
        if (!api.get_file(server_path, commit_id, sf) || !sf.is_completed) {
            throw std::runtime_error("Failed to get file info for download: " + server_path);
        }
        auto client = std::make_shared<FS_CLIENT>(sf.ip, sf.port, getServerId());
        if (!client->login()) {
            throw std::runtime_error("FS_CLIENT login failed for download: " + server_path);
        }
        FileDownloader2 downloader(client, nullptr);
        if (!downloader.download_file(server_path, commit_id , dest_local_path, token)) {
            throw std::runtime_error("Failed to download file: " + server_path);
        }
    }

    void create_directory(const std::string& remote_dir_id,
                          const std::string& /*session_id*/,
                          const std::string& rel_path,
                          const sync_engine::FileMetadata& /*metadata*/) override {
        const std::string server_path = join_remote(remote_dir_id, rel_path);
        common::print_info("Remote create_directory: " + server_path);
        auto* action = new filesync::create_directory_action();
        action->is_hidden = false;
        action->path = common::strcpy(server_path.c_str());
        if (!committer->add_action(filesync::PATH(server_path), action)) {
            has_add_action_error = true;
            throw std::runtime_error("Failed to queue create_directory action: " + server_path);
        }
    }

    void upload_file(const std::string& remote_dir_id,
                     const std::string& /*session_id*/,
                     const std::string& rel_path,
                     const std::string& src_local_path,
                     const sync_engine::FileMetadata& metadata) override {
        const std::string server_path = join_remote(remote_dir_id, rel_path);
        auto fs = std::make_shared<std::ifstream>(src_local_path, std::ios::binary);
        if (!fs->is_open()) {
            throw std::runtime_error("Failed to open local file for upload: " + src_local_path);
        }
        const std::string token = get_token();
        WebAPI api(cfg.server_ip, common::string_format("%d", cfg.server_port), token, "");
        filesync::ServerFile sf;
        if (!api.get_file_info(metadata.hash, metadata.size, sf)) {
            throw std::runtime_error("Failed to get file info for upload: " + server_path);
        }
        if (!sf.is_completed) {
            auto client = std::make_shared<FS_CLIENT>(sf.ip, sf.port, getServerId());
            if (!client->login()) {
                throw std::runtime_error("FS_CLIENT login failed for upload: " + server_path);
            }
            FileUploader2 uploader(client);
            if (!uploader.upload_file(sf, fs, metadata.hash.c_str(), metadata.size, token)) {
                throw std::runtime_error("Failed to upload file: " + server_path);
            }
        }
        auto* action = new filesync::create_file_action();
        action->is_hidden = false;
        std::filesystem::path sp(server_path);
        action->location = common::strcpy(sp.parent_path().string().c_str());
        action->md5 = common::strcpy(metadata.hash.c_str());
        action->name = common::strcpy(sp.filename().string().c_str());
        if (!committer->add_action(filesync::PATH(server_path), action)) {
            has_add_action_error = true;
            throw std::runtime_error("Failed to queue upload_file action: " + server_path);
        }
    }

    void delete_entry(const std::string& remote_dir_id,
                      const std::string& /*session_id*/,
                      const std::string& rel_path,
                      sync_engine::EntryType type,
                      const std::string& commit_id = "") override {
        const std::string server_path = join_remote(remote_dir_id, rel_path);
        auto* action = new filesync::delete_by_path_action();
        action->commit_id = common::strcpy(commit_id.c_str());
        action->file_type = (type == sync_engine::EntryType::Directory) ? 2 : 1;
        action->path = common::strcpy(server_path.c_str());
        if (!committer->add_action(filesync::PATH(server_path), action)) {
            has_add_action_error = true;
            throw std::runtime_error("Failed to queue delete_entry action: " + server_path);
        }
    }

    std::string begin_sync(const std::string& /*remote_dir_id*/,
                           const std::string& /*base_version*/,
                           bool /*force*/) override {
        has_add_action_error = false;
        return {};
    }

    std::string commit_sync(const std::string& /*remote_dir_id*/,
                            const std::string& /*session_id*/,
                            const sync_engine::Manifest& /*new_manifest*/) override {
        if (has_add_action_error) {
            throw std::runtime_error("Cannot commit: one or more add_action calls failed.");
        }
        std::string commit_id;
        if (!committer->commit(get_token(), commit_id)) {
            throw std::runtime_error("Failed to commit changes.");
        }
        return commit_id;
    }

private:
    static std::string join_remote(const std::string& remote_dir_id, const std::string& rel_path) {
        if (remote_dir_id.empty() || remote_dir_id == "/") {
            return "/" + rel_path;
        }
        if (remote_dir_id.back() == '/') {
            return remote_dir_id + rel_path;
        }
        return remote_dir_id + "/" + rel_path;
    }

    std::string get_token() {
        if (cached_token.empty()) {
            cached_token = filesync::FileSync::getToken(account, cfg.debug_mode);
        }
        return cached_token;
    }

    const filesync::CONFIG& cfg;
    const std::string&account;
    std::string cached_token;
    bool has_add_action_error = false;
    ILogger* logger=getLogger();
    std::unique_ptr<filesync::IChangeCommitter> committer;
};

}  // namespace filesync
