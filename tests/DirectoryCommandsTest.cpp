#define BOOST_TEST_MODULE DirectoryCommandsTest
#include <boost/test/included/unit_test.hpp>

#include "sync_engine/DirectoryCommands.hpp"

#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sync_engine;
namespace tt = boost::test_tools;

namespace {

std::string type_tag(EntryType type) {
    return type == EntryType::Directory ? "DIR" : "FILE";
}

class MockLocalFileSystem final : public ILocalFileSystem {
public:
    Manifest initial_manifest;
    std::set<std::string> fail_verify_for_rel_paths;

    std::vector<std::string> created_dirs;
    std::vector<std::string> moved_files;
    std::vector<std::string> deleted_entries;
    std::vector<std::string> op_log;
    int cleanup_calls = 0;

    Manifest scan_directory(const std::string& /*local_dir*/) override {
        return initial_manifest;
    }

    std::string resolve_path(const std::string& local_dir,
                             const std::string& rel_path) const override {
        return local_dir + "/" + rel_path;
    }

    std::string make_staging_path(const std::string& local_dir,
                                  const std::string& rel_path) override {
        std::string staged =
            local_dir + "/.sync-staging/item_" + std::to_string(next_stage_id_++);
        staged_to_rel_[staged] = rel_path;
        return staged;
    }

    bool verify_file(const std::string& file_path,
                     const FileMetadata& /*expected*/) const override {
        auto it = staged_to_rel_.find(file_path);
        if (it != staged_to_rel_.end() &&
            fail_verify_for_rel_paths.count(it->second) > 0) {
            return false;
        }
        return true;
    }

    void create_directory(const std::string& /*local_dir*/,
                          const std::string& rel_path) override {
        created_dirs.push_back(rel_path);
        op_log.push_back("MKDIR:" + rel_path);
    }

    void move_into_place(const std::string& /*staged_path*/,
                         const std::string& /*local_dir*/,
                         const std::string& rel_path) override {
        moved_files.push_back(rel_path);
        op_log.push_back("MOVE:" + rel_path);
    }

    void delete_entry(const std::string& /*local_dir*/,
                      const std::string& rel_path,
                      EntryType type) override {
        deleted_entries.push_back(rel_path);
        op_log.push_back("DEL_" + type_tag(type) + ":" + rel_path);
    }

    void cleanup_staging(const std::string& /*local_dir*/) noexcept override {
        ++cleanup_calls;
    }

private:
    int next_stage_id_ = 0;
    std::map<std::string, std::string> staged_to_rel_;
};

class MockRemoteServer final : public IRemoteServer {
public:
    Manifest server_manifest;
    std::string next_session_id = "sess-100";
    std::string committed_version = "v43";
    std::string fail_upload_on_path;

    std::vector<std::string> downloaded_files;
    std::vector<std::string> created_dirs;
    std::vector<std::string> uploaded_files;
    std::vector<std::string> updated_files;
    std::vector<std::string> deleted_entries;
    std::vector<std::string> aborted_sessions;
    std::vector<std::string> op_log;
    int begin_sync_calls = 0;
    int commit_sync_calls = 0;
    bool last_force_flag = false;

    Manifest fetch_manifest(const std::string& /*remote_dir_id*/,
                            const std::string& /*version*/) override {
        return server_manifest;
    }

    void download_file(const std::string& /*remote_dir_id*/,
                       const std::string& /*version*/,
                       const std::string& rel_path,
                       const std::string& /*dest_local_path*/) override {
        downloaded_files.push_back(rel_path);
    }

    void create_directory(const std::string& /*remote_dir_id*/,
                          const std::string& /*session_id*/,
                          const std::string& rel_path,
                          const FileMetadata& /*metadata*/) override {
        created_dirs.push_back(rel_path);
        op_log.push_back("MKDIR:" + rel_path);
    }

    void upload_file(const std::string& /*remote_dir_id*/,
                     const std::string& /*session_id*/,
                     const std::string& rel_path,
                     const std::string& /*src_local_path*/,
                     const FileMetadata& /*metadata*/) override {
        if (rel_path == fail_upload_on_path) {
            throw std::runtime_error("Simulated upload error: " + rel_path);
        }
        uploaded_files.push_back(rel_path);
        op_log.push_back("UPLOAD:" + rel_path);
    }

    void update_file(const std::string& /*remote_dir_id*/,
                     const std::string& /*session_id*/,
                     const std::string& rel_path,
                     const std::string& /*src_local_path*/,
                     const FileMetadata& /*metadata*/) override {
        updated_files.push_back(rel_path);
        op_log.push_back("UPDATE:" + rel_path);
    }

    void delete_entry(const std::string& /*remote_dir_id*/,
                      const std::string& /*session_id*/,
                      const std::string& rel_path,
                      EntryType type,
                      const std::string& /*commit_id*/ = "") override {
        deleted_entries.push_back(rel_path);
        op_log.push_back("DEL_" + type_tag(type) + ":" + rel_path);
    }

    std::string begin_sync(const std::string& /*remote_dir_id*/,
                           const std::string& /*base_version*/,
                           bool force) override {
        ++begin_sync_calls;
        last_force_flag = force;
        return next_session_id;
    }

    std::string commit_sync(const std::string& /*remote_dir_id*/,
                            const std::string& /*session_id*/,
                            const Manifest& /*new_manifest*/) override {
        ++commit_sync_calls;
        return committed_version;
    }

    void abort_sync(const std::string& /*remote_dir_id*/,
                    const std::string& session_id) noexcept override {
        aborted_sessions.push_back(session_id);
    }
};

struct SyncFixture {
    MockLocalFileSystem local_fs;
    MockRemoteServer server;

    SyncFixture() {
        local_fs.initial_manifest.files = {
            {"keep.txt",              {EntryType::RegularFile, "hash-same",  100}},
            {"changed.txt",           {EntryType::RegularFile, "hash-local", 200}},
            {"local_dir",             {EntryType::Directory,   "",           0}},
            {"local_dir/local.txt",   {EntryType::RegularFile, "hash-lonly", 300}},
        };

        server.server_manifest.version = "v42";
        server.server_manifest.files = {
            {"keep.txt",              {EntryType::RegularFile, "hash-same",   100}},
            {"changed.txt",           {EntryType::RegularFile, "hash-server", 250}},
            {"server_dir",            {EntryType::Directory,   "",            0}},
            {"server_dir/server.txt", {EntryType::RegularFile, "hash-sonly",  400}},
        };
    }
};

}  // namespace

// =============================================================================
// RevertCommand Tests
// =============================================================================
BOOST_FIXTURE_TEST_SUITE(RevertCommandSuite, SyncFixture)

BOOST_AUTO_TEST_CASE(handles_all_four_cases_and_directory_ordering) {
    RevertCommand::Options opts{"/workspace/app", "dir-1", "v42", false};
    RevertCommand cmd(local_fs, server, opts);

    CommandResult res = cmd.execute();

    BOOST_TEST(res.applied);
    BOOST_TEST(res.resulting_version == "v42");

    const std::vector<std::string> expected_delete = {"local_dir", "local_dir/local.txt"};
    const std::vector<std::string> expected_create = {"server_dir", "server_dir/server.txt"};
    const std::vector<std::string> expected_update = {"changed.txt"};
    const std::vector<std::string> expected_keep = {"keep.txt"};

    BOOST_TEST(res.plan.to_delete == expected_delete, tt::per_element());
    BOOST_TEST(res.plan.to_create == expected_create, tt::per_element());
    BOOST_TEST(res.plan.to_update == expected_update, tt::per_element());
    BOOST_TEST(res.plan.to_keep == expected_keep, tt::per_element());

    // Only regular files are downloaded; directories are created locally.
    const std::vector<std::string> expected_downloads = {"server_dir/server.txt", "changed.txt"};
    BOOST_TEST(server.downloaded_files == expected_downloads, tt::per_element());

    // Exact mutation order: bottom-up delete -> top-down mkdir -> move staged files.
    const std::vector<std::string> expected_ops = {
        "DEL_FILE:local_dir/local.txt",
        "DEL_DIR:local_dir",
        "MKDIR:server_dir",
        "MOVE:server_dir/server.txt",
        "MOVE:changed.txt",
    };
    BOOST_TEST(local_fs.op_log == expected_ops, tt::per_element());
    BOOST_TEST(local_fs.cleanup_calls == 1);
}

BOOST_AUTO_TEST_CASE(handles_file_to_directory_type_flip) {
    local_fs.initial_manifest.files = {
        {"config", {EntryType::RegularFile, "hash-old", 50}},
    };
    server.server_manifest.files = {
        {"config",          {EntryType::Directory,   "",         0}},
        {"config/app.json", {EntryType::RegularFile, "hash-new", 80}},
    };

    RevertCommand::Options opts{"/workspace/app", "dir-1", "v42", false};
    RevertCommand cmd(local_fs, server, opts);
    CommandResult res = cmd.execute();

    BOOST_TEST(res.applied);
    const std::vector<std::string> expected_ops = {
        "DEL_FILE:config",
        "MKDIR:config",
        "MOVE:config/app.json",
    };
    BOOST_TEST(local_fs.op_log == expected_ops, tt::per_element());
}

BOOST_AUTO_TEST_CASE(dry_run_has_no_side_effects) {
    RevertCommand::Options opts{"/workspace/app", "dir-1", "v42", true};
    RevertCommand cmd(local_fs, server, opts);

    CommandResult res = cmd.execute();

    BOOST_TEST(!res.applied);
    BOOST_TEST(server.downloaded_files.empty());
    BOOST_TEST(local_fs.op_log.empty());
    BOOST_TEST(local_fs.cleanup_calls == 0);
}

BOOST_AUTO_TEST_CASE(hash_verification_failure_leaves_local_untouched) {
    local_fs.fail_verify_for_rel_paths.insert("changed.txt");

    RevertCommand::Options opts{"/workspace/app", "dir-1", "v42", false};
    RevertCommand cmd(local_fs, server, opts);

    BOOST_CHECK_THROW(cmd.execute(), std::runtime_error);
    BOOST_TEST(local_fs.op_log.empty());
    BOOST_TEST(local_fs.cleanup_calls == 1);
}

BOOST_AUTO_TEST_CASE(rejects_path_traversal_and_trailing_slashes) {
    server.server_manifest.files["../escape.txt"] = {EntryType::RegularFile, "h", 1};
    RevertCommand::Options opts{"/workspace/app", "dir-1", "v42", false};
    BOOST_CHECK_THROW(RevertCommand(local_fs, server, opts).execute(), std::invalid_argument);

    server.server_manifest.files.erase("../escape.txt");
    server.server_manifest.files["bad_dir/"] = {EntryType::Directory, "", 0};
    BOOST_CHECK_THROW(RevertCommand(local_fs, server, opts).execute(), std::invalid_argument);
}

BOOST_AUTO_TEST_SUITE_END()

// =============================================================================
// SyncDirectoryCommand Tests
// =============================================================================
BOOST_FIXTURE_TEST_SUITE(SyncDirectoryCommandSuite, SyncFixture)

BOOST_AUTO_TEST_CASE(handles_all_four_cases_and_directory_ordering) {
    SyncDirectoryCommand::Options opts{"/workspace/app", "dir-1", true, false};
    SyncDirectoryCommand cmd(local_fs, server, opts);

    CommandResult res = cmd.execute();

    BOOST_TEST(res.applied);
    BOOST_TEST(res.resulting_version == "v43");
    BOOST_TEST(server.begin_sync_calls == 1);
    BOOST_TEST(server.last_force_flag);
    BOOST_TEST(server.commit_sync_calls == 1);
    BOOST_TEST(server.aborted_sessions.empty());

    // Exact mutation order: bottom-up delete -> top-down create -> update.
    const std::vector<std::string> expected_ops = {
        "DEL_FILE:server_dir/server.txt",
        "DEL_DIR:server_dir",
        "MKDIR:local_dir",
        "UPLOAD:local_dir/local.txt",
        "UPDATE:changed.txt",
    };
    BOOST_TEST(server.op_log == expected_ops, tt::per_element());
}

BOOST_AUTO_TEST_CASE(handles_directory_to_file_type_flip) {
    server.server_manifest.files = {
        {"config",          {EntryType::Directory,   "",         0}},
        {"config/old.json", {EntryType::RegularFile, "hash-old", 20}},
    };
    local_fs.initial_manifest.files = {
        {"config", {EntryType::RegularFile, "hash-new", 60}},
    };

    SyncDirectoryCommand::Options opts{"/workspace/app", "dir-1", true, false};
    SyncDirectoryCommand cmd(local_fs, server, opts);
    CommandResult res = cmd.execute();

    BOOST_TEST(res.applied);
    const std::vector<std::string> expected_ops = {
        "DEL_FILE:config/old.json",
        "DEL_DIR:config",
        "UPLOAD:config",
    };
    BOOST_TEST(server.op_log == expected_ops, tt::per_element());
}

BOOST_AUTO_TEST_CASE(identical_directories_short_circuit) {
    server.server_manifest.files = local_fs.initial_manifest.files;

    SyncDirectoryCommand::Options opts{"/workspace/app", "dir-1", true, false};
    SyncDirectoryCommand cmd(local_fs, server, opts);
    CommandResult res = cmd.execute();

    BOOST_TEST(res.applied);
    BOOST_TEST(res.plan.to_keep.size() == 4U);
    BOOST_TEST(server.begin_sync_calls == 0);
    BOOST_TEST(server.commit_sync_calls == 0);
}

BOOST_AUTO_TEST_CASE(upload_failure_aborts_session) {
    server.fail_upload_on_path = "local_dir/local.txt";

    SyncDirectoryCommand::Options opts{"/workspace/app", "dir-1", true, false};
    SyncDirectoryCommand cmd(local_fs, server, opts);

    BOOST_CHECK_THROW(cmd.execute(), std::runtime_error);
    BOOST_TEST(server.begin_sync_calls == 1);
    BOOST_TEST(server.commit_sync_calls == 0);
    const std::vector<std::string> expected_aborts = {"sess-100"};
    BOOST_TEST(server.aborted_sessions == expected_aborts, tt::per_element());
}

BOOST_AUTO_TEST_SUITE_END()
