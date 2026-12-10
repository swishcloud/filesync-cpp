#include "filesync/cmd.h"
#include "common.h"
#include "filesync/filesync.h"
namespace
{
    std::string normalize_monitor_path(const std::string& p)
    {
        std::string res = p;
        while (res.size() > 1 && res.back() == '/')
        {
            res.pop_back();
        }
        return res;
    }

    bool validate_monitor_paths(const std::vector<filesync::PATH>& paths, std::string& err_msg)
    {
        std::vector<std::string> normalized;
        normalized.reserve(paths.size());
        for (const auto& p : paths)
        {
            std::string np = normalize_monitor_path(p.string());
            if (np.empty() || np == "/")
            {
                err_msg = "Error: monitor_path cannot be root dir '/'.";
                return false;
            }
            normalized.push_back(std::move(np));
        }
        for (size_t i = 0; i < normalized.size(); ++i)
        {
            for (size_t j = i + 1; j < normalized.size(); ++j)
            {
                const std::string& a = normalized[i];
                const std::string& b = normalized[j];
                if (a == b ||
                    (a.size() < b.size() && b.compare(0, a.size(), a) == 0 && b[a.size()] == '/') ||
                    (b.size() < a.size() && a.compare(0, b.size(), b) == 0 && a[b.size()] == '/'))
                {
                    err_msg = "Error: monitor_paths cannot overlap: " + a + " and " + b;
                    return false;
                }
            }
        }
        return true;
    }
}

void SyncCMD::reg(CLI::App *parent)
{
    auto sync = parent->add_subcommand("sync", "syncing everything")->require_subcommand();
    sync->add_option("--account", account, "your account name")->required();
    sync->callback([this]()
                   { callback(); });
    addRunCmd(sync);
    addConfigureCmd(sync);
}

void SyncCMD::callback()
{
    common::print_debug("CMD END");
}
void SyncCMD::addRunCmd(CLI::App *parent)
{
    auto run = parent->add_subcommand("run", "run as a service");
    bool fa = false;
    run->callback([this]()
                  {

    common::print_info("login account:" + account);
    filesync::CONFIG cfg;
    auto err = cfg.load();
    if (err)
    {
        filesync::print_info(err.message());
        return;
    }
    filesync::FileSync *filesync = new filesync::FileSync{common::strcpy("/"), cfg};
    filesync->account = account;
    filesync->non_interactive = true;
    try
    {
        // conect to tcp server
        filesync::FSConnectResult connect_res = filesync->connect(cfg.server_ip, common::string_format("%d", cfg.server_tcp_port));
        // configuration
        filesync::PartitionConf conf = filesync::PartitionConf::create(cfg.debug_mode, connect_res.partition_id, true);
        conf.first_commit_id = connect_res.first_commit_id;
        conf.max_commit_id = connect_res.max_commit_id;
        filesync->conf = conf;

        common::error err=filesync->check_sync_path();
        if(err){
            common::print_info(err.message());
            return;
        }
        std::string mp_err;
        if (!validate_monitor_paths(filesync->conf.monitor_paths, mp_err))
        {
            common::print_info(mp_err);
            return;
        }
        filesync->db->init(filesync->conf.db_path.c_str());
        if(!filesync->get_all_server_files(filesync::GET_SERVER_FILES_RETRY_MAX_TIMES))
        {
            filesync::print_info("errors while getting server files");
            return;
        }
        bool process_monitor = false;
        while (1)
        {
            if (!filesync->get_file_changes())
            {
                continue;
            }
            if (!filesync->sync_server())
            {
                continue;
            }

            bool procoss_monitor_failed = false;
            if (process_monitor)
            {
                while (auto local_change = filesync->get_local_file_change())
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    auto changedPath = filesync::PATH(local_change->path,true);
                    if (!filesync->sync_local_added_or_modified(changedPath.string().c_str()))
                    {
                        procoss_monitor_failed = true;
                    }
                    if (!filesync->sync_local_deleted(changedPath.string().c_str()))
                    {
                        procoss_monitor_failed = true;
                    }
                    delete local_change;
                }
            }
            else
            {
                if (!filesync->sync_local_added_or_modified(filesync->conf.sync_path.string().c_str()))
                {
                    continue;
                }
                if (!filesync->sync_local_deleted(NULL))
                {
                    continue;
                }
                process_monitor = true;
                filesync::print_info("begin processing  monitor...");
            }
            if (!procoss_monitor_failed)
            {
                std::string commit_id;
                if (!filesync->committer->commit(filesync::FileSync::getToken(account,cfg.debug_mode,false), commit_id))
                    process_monitor = false;
            }
            else
            {

                process_monitor = false;
                filesync->committer->clear();
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5000));
        }
    }
    catch (const std::exception &ex)
    {
        common::print_info(ex.what());
    }
    delete (filesync); });
}
void SyncCMD::addConfigureCmd(CLI::App *parent)
{
    auto configure = parent->add_subcommand("configure", "configure arguments");
    configure->add_option("--sync_path", syncPath, "configure the path to sync");
    configure->add_option("--monitor_path", monitorPaths, "configure monitor paths (cannot be '/' or overlap)");
    configure->callback([this]()
                        { 
    filesync::CONFIG cfg;
    auto err = cfg.load();
    if (err)
    {
        filesync::print_info(err.message());
        return;
    }
    filesync::FileSync *filesync = new filesync::FileSync{common::strcpy("/"), cfg};
    filesync->account = account;
    filesync->non_interactive = true;
    // conect to tcp server
    filesync::FSConnectResult connect_res = filesync->connect(cfg.server_ip, common::string_format("%d", cfg.server_tcp_port));
    filesync::PartitionConf conf = filesync::PartitionConf::create(cfg.debug_mode, connect_res.partition_id, true);
    if (!syncPath.empty())
    {
        if (!conf.sync_path.string().empty())
        {
            common::print_info("Error:the file sync path is already configured.");
            return;
        }
        conf.sync_path = syncPath;
    }
    if (!monitorPaths.empty())
    {
        std::vector<filesync::PATH> candidate_paths = conf.monitor_paths;
        for (const auto& mp : monitorPaths)
        {
            candidate_paths.emplace_back(mp);
        }
        std::string mp_err;
        if (!validate_monitor_paths(candidate_paths, mp_err))
        {
            common::print_info(mp_err);
            return;
        }
        conf.monitor_paths = std::move(candidate_paths);
    }
    conf.save(); });
}