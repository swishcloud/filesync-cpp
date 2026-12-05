#include "filesync/filesync.h"
#include "filesync/CLI11.hpp"
#include "filesync/cmd.h"
#include "cmd/DirectoryCommandsAdapter.hpp"
int exit_code = -1;
void begin_export(filesync::PATH path, std::string commit_id, std::string max_commit_id, filesync::PATH destination_folder, std::string account)
{
    common::print_info(common::string_format("exporting server directory %s with content since %s until %s to local directory %s", path.string().c_str(), std::string(commit_id) == "/" ? "first commit" : commit_id.c_str(), max_commit_id.c_str(), destination_folder.string().c_str()));
    commit_id = std::string(commit_id) == "/" ? "" : commit_id;
    if (!std::filesystem::exists(destination_folder.string()))
    {
        std::error_code ec;
        std::filesystem::create_directory(destination_folder.string(), ec);
        if (ec)
        {
            common::print_info(ec.message());
            return;
        }
    }
    else
    {
        if (!std::filesystem::is_directory(destination_folder.string()))
        {
            common::print_debug(common::string_format("the path %s already exists, but it's not a directory", destination_folder.string().c_str()));
            return;
        }
    }
    filesync::CONFIG cfg;
    auto err = cfg.load();
    if (err)
    {
        filesync::print_info(err.message());
        return;
    }
    filesync::FileSync *filesync = new filesync::FileSync{common::strcpy("/"), cfg};
    filesync->account = account;
    filesync->connect(cfg.server_ip, common::string_format("%d", cfg.server_tcp_port));
    std::string first_server_path = path.string();
    std::string export_directory_path = destination_folder.string();
    export_directory_path = (std::filesystem::path{export_directory_path} / common::get_file_name(first_server_path)).string();
    common::makedir(export_directory_path);
    std::vector<std::string> failed_paths;
    auto error = filesync->get_server_files(cfg,account,path.string(), commit_id, max_commit_id, [&failed_paths, first_server_path, export_directory_path, filesync](filesync::ServerFile &file)
                                            {
                                                auto relative_path = common::get_relative_path(first_server_path, file.path);
                                                auto exported_path = (std::filesystem::path{export_directory_path} / relative_path).string();
                                                if (file.is_directory)
                                                {
                                                    common::print_info(common::string_format("creating directory:%s", exported_path.c_str()));
                                                    common::makedir(exported_path);
                                                    return;
                                                }
                                                bool has_downloaded = false;
                                                if (std::filesystem::exists(exported_path))
                                                {
                                                    auto md5 = common::file_md5(exported_path.c_str());
                                                    if (filesync::compare_md5(md5.c_str(), file.md5.c_str()))
                                                    {
                                                        has_downloaded = true;
                                                    }
                                                }
                                                if (has_downloaded)
                                                {
                                                    common::print_info(common::string_format("%s already exists", exported_path.c_str()));
                                                    return;
                                                }
                                                common::error err = filesync->download_file(file.path, file.commit_id, exported_path);
                                                if (err)
                                                {
                                                    filesync->destroy_tcp_client();
                                                    common::print_info(err.message());
                                                    failed_paths.push_back(exported_path);
                                                } });
    if (!error.empty())
    {
        common::print_info(error);
        exit(1);
    }
    if (failed_paths.size() == 0)
    {
        common::print_info("Already exported all files.");
        return;
    }
    else
    {
        common::print_info("the following paths are not exported successfully:");
        for (auto i : failed_paths)
        {
            std::cout << "FAIL:" << i << std::endl;
        }
        return;
    }
}
void begin_server_clean(filesync::CMD_SERVER_CLEAN_OPTION opt)
{
    opt.trash_dir = opt.trash_dir.string() + "/trash";
    std::error_code ec;
    std::filesystem::create_directory(opt.trash_dir.string(), ec);
    if (ec)
    {
        common::print_info(common::string_format("%s:%s", opt.trash_dir.string().c_str(), ec.message().c_str()));
        exit(1);
    }
    common::print_info(common::string_format("begin cleaning all unused files in current server:%s", opt.server_id.c_str()));

    filesync::CONFIG cfg;
    auto err = cfg.load();
    if (err)
    {
        filesync::print_info(err.message());
        return;
    }
    filesync::FileSync *filesync = new filesync::FileSync{common::strcpy("/"), cfg};
    std::string url_path = common::string_format("/api/server-file/tobedeleted?id=%s", opt.server_id.c_str());
    common::http_client c{filesync->cfg.server_ip, common::string_format("%d", filesync->cfg.server_port), url_path.c_str(), ""};
    c.GET();
    if (c.error)
    {
        common::print_info(c.error.message());
        exit(1);
    }
    auto j = json::parse(c.resp_text);
    if (!j["error"].is_null())
    {
        common::print_info(common::string_format("failed to parse the json literal string:%s", j["error"].get<std::string>().c_str()));
        exit(1);
    }
    auto data = j["data"];
    std::vector<filesync::server_file> server_files{};
    for (auto item : data)
    {
        filesync::PATH path = opt.files_path.string() + "/" + item["path"].get<std::string>();
        filesync::server_file server_file{};
        server_file.local_path = path;
        server_file.server_file_id = item["id"].get<std::string>();
        server_files.push_back(server_file);
        common::print_info(common::string_format("path:%s id:%s", path.string().c_str(), server_file.server_file_id.c_str()));
    }
    for (auto &file : server_files)
    {
        std::error_code ec;
        std::string tmp_path = opt.trash_dir.string() + "/" + common::get_file_name(file.local_path.string());

        if (!std::filesystem::is_regular_file(file.local_path.string()))
        {
            common::print_info(common::string_format("ERROR:not found the following path or the path isn't a file:%s", file.local_path.string().c_str()));
            char input[1];
            printf("Do you want to abort procedure or ignore the above error?[Y/N]");
            scanf("%s", &input);
            if (input[0] != 'Y' && input[0] != 'y')
            {
                common::print_info("Aborted");
                exit(1);
            }
        }
        else
        {
            common::movebycmd(file.local_path.string(), tmp_path);
            common::print_info(common::string_format("removed file '%s'", file.local_path.string().c_str()));
        }
        http::UrlValues values;
        values.add("id", file.server_file_id.c_str());
        c.POST("/api/reset-server-file", values.str, "");
        if (c.error)
        {
            common::movebycmd(tmp_path, file.local_path.string());
            common::print_info(c.error.message());
            exit(1);
        }
    }

    common::print_info("Finished");
}
void begin_upload(filesync::CMD_UPLOAD_OPTION opt)
{
    filesync::IChangeCommitter *committer = NULL;
    IWebAPI *api = NULL;
    IFileUploader *uploader = NULL;
    bool upload_ok = false;
    std::shared_ptr<std::istream> fs;
    filesync::CONFIG cfg;
    std::string maxid;
    filesync::ServerFile sf;
    std::shared_ptr<FS_CLIENT> client;
    common::error err;
    if (!(opt.account.empty() ^ opt.token.empty()))
    {
        common::print_info("Either the 'account' or 'token' parameter must be specified, and only one of them can be specified.");
        goto exit;
    }
    common::print_info(common::string_format("md5:%s location:%s", opt.md5.c_str(), opt.location.string().c_str()));
    if (!opt.path.string().empty())
    {
        if (!opt.md5.empty() || opt.size != SIZE_MAX)
        {
            common::print_info(std::string("The parameters 'md5' and 'size' cannot be used with 'path'."));
            goto exit;
        }
        opt.md5 = common::file_md5(opt.path.string().c_str());
        opt.size = common::file_size(opt.path.string().c_str());
        if (opt.filename.empty())
        {
            opt.filename = filesync::file_name(opt.path.string().c_str());
        }
        fs.reset(new std::ifstream(opt.path.string()));
        if (!*fs)
        {
            common::print_info(std::string("Faild to open file ") + opt.path.string());

            goto exit;
        }
    }
    else
    {
        if (opt.size == SIZE_MAX || opt.md5.empty())
        {
            common::print_info(std::string("Please specify the parameters 'size' and 'MD5' when 'path' is not specified."));

            goto exit;
        }
        fs = std::shared_ptr<std::istream>{&std::cin, [](void *) {}};
        if (opt.filename.empty())
        {
            common::print_info("missing 'filename' parameter");

            goto exit;
        }
    }
    err = cfg.load();
    if (cfg.load())
    {
        filesync::print_info(err.message());

        goto exit;
    }
    opt.token = opt.token.empty() ? filesync::FileSync::getToken(opt.account, cfg.debug_mode) : opt.token;
    std::cout << cfg.server_ip << " " << cfg.server_port << std::endl;

    api = new WebAPI(cfg.server_ip, common::string_format("%d", cfg.server_port), opt.token, maxid);
    if (!api->get_file_info(opt.md5, opt.size, sf))
    {
        common::print_debug("Failed to get file info");

        goto exit;
    }
    std::cout << "file info: \n"
              << sf << std::endl;
    if (sf.is_completed)
    {
        common::print_info("file already exists in server");
        upload_ok = true;
    }
    else
    {
        client = std::make_shared<FS_CLIENT>(sf.ip, sf.port, getServerId());
        if (!client->login())
        {
            std::cout << "login failed" << std::endl;

            goto exit;
        }
        uploader = new FileUploader2(client);
        upload_ok = uploader->upload_file(sf, fs, opt.md5.c_str(), opt.size, opt.token);
    }
    if (upload_ok)
    {
        filesync::create_file_action *action = new filesync::create_file_action();
        action->is_hidden = false;
        action->location = common::strcpy(opt.location.string().c_str());
        action->md5 = common::strcpy(opt.md5.c_str());
        action->name = common::strcpy(opt.filename.c_str());
        std::unique_ptr<ILogger> logger = std::make_unique<Logger>("filesync", filesync::verbose ? Logger::LogLevel::DEBUG : Logger::LogLevel::INFO);
        committer = new filesync::ChangeCommitter(cfg.server_ip, cfg.server_port, *logger);
        committer->add_action(filesync::PATH(opt.location.string()), action);
        std::string commit_id;
        if (committer->commit(opt.token, commit_id))
        {
            common::print_info("Finished.\r\ncommit id:" + commit_id);
            exit_code = 0;
            goto exit;
        }
    }
    std::cout << "Failed to upload file." << std::endl;
exit:
    delete committer;
    delete api;
    delete uploader;
}
void begin_upload2(filesync::CMD_UPLOAD_OPTION opt)
{
    common::print_info(common::string_format("md5:%s location:%s", opt.md5.c_str(), opt.location.string().c_str()));
    /*std::this_thread::sleep_for(std::chrono::milliseconds(5000));
    for (std::string line; std::getline(std::cin, line);)
    {
        common::print_info(line);
    }*/
    std::shared_ptr<std::istream> fs;
    if (!opt.path.string().empty())
    {
        if (opt.size != SIZE_MAX)
        {
            common::print_info(std::string("parameter PATH and parameter SIZE can not be used together."));
            return;
        }
        opt.md5 = common::file_md5(opt.path.string().c_str());
        opt.size = common::file_size(opt.path.string().c_str());
        if (opt.filename.empty())
        {
            opt.filename = filesync::file_name(opt.path.string().c_str());
        }
        fs.reset(new std::ifstream(opt.path.string()));
        if (!*fs)
        {
            common::print_info(std::string("Faild to open file ") + opt.path.string());
            return;
        }
    }
    else
    {
        if (opt.size == SIZE_MAX)
        {
            common::print_info(std::string("please specify the parameter SIZE."));
            return;
        }
        if (opt.md5.empty())
        {
            common::print_info(std::string("please specify the parameter MD5 when PATH not specified."));
            return;
        }
        fs = std::shared_ptr<std::istream>{&std::cin, [](void *) {}};
        if (opt.filename.empty())
        {
            common::print_info("missing filename parameter");
            return;
        }
    }
    filesync::CONFIG cfg;
    auto err = cfg.load();
    if (err)
    {
        filesync::print_info(err.message());
        return;
    }
    filesync::FileSync *filesync = new filesync::FileSync{common::strcpy("/"), cfg};
    filesync->account = opt.account;
    if (opt.account.empty() && opt.token.empty() || !opt.account.empty() && !opt.token.empty())
    {
        common::print_info("required a account parameter or a token parameter, and only one of both.");
        return;
    }
    auto token = opt.token.empty() ? filesync->get_token(filesync->account) : opt.token;
    bool upload_ok = filesync->upload_file(fs, opt.md5.c_str(), opt.size, token);
    if (upload_ok)
    {
        filesync::create_file_action *action = new filesync::create_file_action();
        action->is_hidden = false;
        action->location = common::strcpy(opt.location.string().c_str());
        action->md5 = common::strcpy(opt.md5.c_str());
        action->name = common::strcpy(opt.filename.c_str());
        filesync->committer->add_action(filesync::PATH(opt.location.string()), action);
        std::string commit_id;
        if (filesync->committer->commit(token, commit_id))
        {
            common::print_info("Finished.\r\ncommit id:" + commit_id);
            exit_code = 0;
        }
    }
}
void CMD_REPORT(CLI::App *parent)
{
    auto opt = std::shared_ptr<filesync::CMD_EXPORT_OPTION>{new filesync::CMD_EXPORT_OPTION};
    auto export_cmd = parent->add_subcommand("export", "export files");
    export_cmd->add_option("--account", opt->account, "your account name")->required();
    export_cmd->add_option("--path", opt->path, "the path to export")->required();
    export_cmd->add_option("--commit_id", opt->commit_id, "the commit id of a path")->required();
    export_cmd->add_option("--max_commit_id", opt->max_commit_id, "the max commit id of subfiles to query")->required();
    export_cmd->add_option("--dest", opt->destination_folder, "the destination folder where save exported files")->required();
    export_cmd->callback([opt]()
                         { begin_export(opt->path, opt->commit_id, opt->max_commit_id, opt->destination_folder, opt->account); });
}
void CMD_SERVER_CLEAN(CLI::App *parent)
{
    auto server_cmd = parent->add_subcommand("server", "server command");
    auto clean_cmd = server_cmd->add_subcommand("clean", "clean all server files which not used");
    auto opt = std::shared_ptr<filesync::CMD_SERVER_CLEAN_OPTION>{new filesync::CMD_SERVER_CLEAN_OPTION};
    clean_cmd->add_option("--server_id", opt->server_id, "server id")->required();
    clean_cmd->add_option("--files_path", opt->files_path, "the path of files repo")->required();
    clean_cmd->add_option("--trash_dir", opt->trash_dir, "the path to save deleted files temporarily")->required();
    clean_cmd->callback([opt]()
                        { begin_server_clean(*opt); });
}
void CMD_UPLOAD(CLI::App *parent)
{
    auto upload_cmd = parent->add_subcommand("upload", "upload a file");
    auto opt = std::shared_ptr<filesync::CMD_UPLOAD_OPTION>{new filesync::CMD_UPLOAD_OPTION};
    opt->size = SIZE_MAX;
    upload_cmd->add_option("--filename", opt->filename, "the filename to save on server");
    upload_cmd->add_option("--md5", opt->md5, "the md5 of file to upload");
    upload_cmd->add_option("--location", opt->location, "the server path where save the uploaded file")->required();
    upload_cmd->add_option("--token", opt->token);
    upload_cmd->add_option("--account", opt->account);
    upload_cmd->add_option("--path", opt->path, "the file to upload");
    upload_cmd->add_option("--size", opt->size);
    upload_cmd->callback([opt]()
                         { begin_upload(*opt); });
}
int filesync::run(int argc, const char *argv[])
{
    setlocale(LC_ALL, "zh_CN.UTF-8");
    CLI::App app("filesync tool");
    std::string listen_port, files_path;
    int thread_count;
    int heartbeat_timeout;

    app.add_option("-v,--verbose", filesync::verbose, "enable verbose output");

    auto listen = app.add_subcommand("listen", "listen as a server node");
    listen->add_option("--listen_port", listen_port, "the tcp listen port")->required();
    listen->add_option("--thread_count", thread_count, "the thread count to handle multiple clients simultaneously")->default_val(2);
    listen->add_option("--heartbeat_timeout", heartbeat_timeout, "the heartbeat timeout")->default_val(30);
    listen->callback([&listen_port, &files_path, &thread_count, &heartbeat_timeout]()
                     { 
    int port = std::stoi(listen_port);
    filesync::SERVER server(port, thread_count);
    filesync::CLIENT client("127.0.0.1", port, server);
    ServerMonitor sm(server,client);
    sm.Monitor();
    client.client.setHeartbeatTimeout(heartbeat_timeout);
    client.connect();
    server.listen(); });

    CMD_REPORT(&app);
    CMD_SERVER_CLEAN(&app);
    CMD_UPLOAD(&app);
    std::vector<std::unique_ptr<CMDBase>> cmds;
    cmds.push_back(std::unique_ptr<CMDBase>{new LoginCMD()});
    cmds.push_back(std::unique_ptr<CMDBase>{new SyncCMD()});
    cmds.push_back(std::unique_ptr<CMDBase>{new DownloadCMD()});
    cmds.push_back(std::unique_ptr<CMDBase>{new RevertCMD()});
    cmds.push_back(std::unique_ptr<CMDBase>{new SyncDirCMD()});
    for (auto &cmd : cmds)
    {
        cmd->reg(&app);
    }
    CLI11_PARSE(app, argc, argv);
    return exit_code;
}
void DownloadCMD::reg(CLI::App *parent)
{
    auto download = parent->add_subcommand("download", "download file from server");
    download->add_option("--account", account, "your account name");
    download->add_option("--path", path, "the file path in the server")->required();
    download->add_option("--commit_id", commit_id, "the commit ID of the file")->required();
    download->add_option("--save_path", save_path, "the path to save the downloaded file")->required();
    download->add_option("--token", token, "the token for authentication");
    download->callback([this]()
                       { callback(); });
    auto share_cmd = parent->add_subcommand("share", "file sharing");
    auto share_download_cmd = share_cmd->add_subcommand("download", "download shared file from server");
    share_download_cmd->add_option("--path", path, "the file path in the server")->required();
    share_download_cmd->add_option("--token", token, "the token for authentication")->required();
    share_download_cmd->add_option("--save_path", save_path, "the path to save the downloaded file")->required();
    share_download_cmd->callback([this]()
                                 { shared_callback(); });
}
void DownloadCMD::shared_callback()
{
    save_path = filesync::get_save_path(path, save_path);
    filesync::CONFIG cfg;
    auto err = cfg.load();
    if (err)
    {
        filesync::print_info(err.message());
        return;
    }
    std::cout << cfg.server_ip << " " << cfg.server_port << std::endl;
    IWebAPI *api = new WebAPI(cfg.server_ip, common::string_format("%d", cfg.server_port), token, "");
    filesync::ServerFile sf;
    int res = api->get_share(path, sf);
    delete api;
    if (!res)
    {
        common::print_debug("Failed to get file info");
        return;
    }
    if (!sf.is_completed)
    {
        common::print_info("the file doesn't exist in server");
        return;
    }
    std::cout << "file info: \n"
              << sf << std::endl;
    std::shared_ptr<FS_CLIENT> client = std::make_shared<FS_CLIENT>(sf.ip, sf.port, getServerId());
    if (!client->login())
    {
        std::cout << "login failed" << std::endl;
        return;
    }
    size_t written = 0;
    auto receiveCB = [&](int size)
    {
        written += size;
        std::cout << written << "/" << sf.size << " " << (written * 10000 / sf.size) / (double)100 << "%" << std::endl;
    };
    IFileDownloader *downloader = new FileDownloader2(client, receiveCB);
    int success = downloader->download_file(path, sf.commit_id, save_path, token);
    std::cout << "DOWNLOAD " << (success ? "succeeded" : "failed") << std::endl;
    if (success)
    {
        exit_code = 0;
    }
    delete downloader;
}
void DownloadCMD::callback()
{
    save_path = filesync::get_save_path(path, save_path);
    if (!(account.empty() ^ token.empty()))
    {
        common::print_info("Either the 'account' parameter or the 'token' parameter must be specified, and only one of them can be specified.");
        return;
    }
    filesync::CONFIG cfg;
    auto err = cfg.load();
    if (err)
    {
        filesync::print_info(err.message());
        return;
    }
    token = token.empty() ? filesync::FileSync::getToken(account, cfg.debug_mode) : token;
    std::cout << cfg.server_ip << " " << cfg.server_port << std::endl;
    IWebAPI *api = new WebAPI(cfg.server_ip, common::string_format("%d", cfg.server_port), token, "");
    filesync::ServerFile sf;
    int res = api->get_file(path, commit_id, sf);
    delete api;
    if (!res)
    {
        common::print_debug("Failed to get file info");
        return;
    }
    if (!sf.is_completed)
    {
        common::print_info("the file doesn't exist in server");
        return;
    }
    std::cout << "file info: \n"
              << sf << std::endl;
    std::shared_ptr<FS_CLIENT> client = std::make_shared<FS_CLIENT>(sf.ip, sf.port, getServerId());
    if (!client->login())
    {
        std::cout << "login failed" << std::endl;
        return;
    }
    size_t written = 0;
    auto receiveCB = [&](int size)
    {
        written += size;
        std::cout << written << "/" << sf.size << " " << (written * 10000 / sf.size) / (double)100 << "%" << std::endl;
    };
    IFileDownloader *downloader = new FileDownloader2(client, receiveCB);
    int success = downloader->download_file(path, commit_id, save_path, token);
    std::cout << "DOWNLOAD " << (success ? "succeeded" : "failed") << std::endl;
    if (success)
    {
        exit_code = 0;
    }
    delete downloader;
}

namespace
{
    struct PlanTreeNode
    {
        std::map<std::string, PlanTreeNode> children;
        std::string action;
    };

    void insert_plan_path(PlanTreeNode& root, const std::string& path, const std::string& action)
    {
        PlanTreeNode* cur = &root;
        size_t start = 0;
        while (start < path.size())
        {
            size_t slash = path.find('/', start);
            std::string part = (slash == std::string::npos)
                ? path.substr(start)
                : path.substr(start, slash - start);
            if (!part.empty())
            {
                cur = &cur->children[part];
            }
            if (slash == std::string::npos)
            {
                break;
            }
            start = slash + 1;
        }
        cur->action = action;
    }

    void print_plan_tree(const PlanTreeNode& node, const std::string& prefix)
    {
        size_t idx = 0;
        const size_t total = node.children.size();
        for (const auto& [name, child] : node.children)
        {
            const bool is_last = (++idx == total);
            const std::string connector = is_last ? "└── " : "├── ";
            const std::string label = child.action.empty()
                ? name
                : common::string_format("%s [%s]", name.c_str(), child.action.c_str());
            common::print_info(prefix + connector + label);
            if (!child.children.empty())
            {
                print_plan_tree(child, prefix + (is_last ? "    " : "│   "));
            }
        }
    }

    void print_sync_plan_details(const sync_engine::ReconciliationPlan& plan)
    {
        PlanTreeNode root;
        for (const auto& path : plan.to_create)
        {
            insert_plan_path(root, path, "create");
        }
        for (const auto& path : plan.to_update)
        {
            insert_plan_path(root, path, "update");
        }
        for (const auto& path : plan.to_delete)
        {
            insert_plan_path(root, path, "delete");
        }
        for (const auto& path : plan.to_keep)
        {
            insert_plan_path(root, path, "keep");
        }
        print_plan_tree(root, "");
    }
}

void RevertCMD::reg(CLI::App *parent)
{
    auto revert_cmd = parent->add_subcommand("revert", "revert local directory to a server version");
    revert_cmd->add_option("--account", account, "your account name")->required();
    revert_cmd->add_option("--remote_dir", remote_dir, "the remote directory path/id")->required();
    revert_cmd->add_option("--local_dir", local_dir, "the local directory path")->required();
    revert_cmd->add_option("--version", target_version, "target server version (default: latest)")->default_val("latest");
    revert_cmd->add_flag("--dry-run", dry_run, "compute plan without modifying local files");
    revert_cmd->callback([this]() { callback(); });
}

void RevertCMD::callback()
{
    filesync::CONFIG cfg;
    auto err = cfg.load();
    if (err)
    {
        filesync::print_info(err.message());
        return;
    }

    filesync::LocalFileSystemAdapter local_fs;
    filesync::RemoteServerAdapter remote_server(cfg,account);
    sync_engine::RevertCommand::Options opts{local_dir, remote_dir, target_version, dry_run};
    sync_engine::RevertCommand cmd(local_fs, remote_server, opts);

    auto result = cmd.execute();
    common::print_info(common::string_format(
        "Revert %s (version=%s): create=%zu, update=%zu, delete=%zu, keep=%zu",
        result.applied ? "applied" : "dry-run",
        result.resulting_version.c_str(),
        result.plan.to_create.size(),
        result.plan.to_update.size(),
        result.plan.to_delete.size(),
        result.plan.to_keep.size()));
    print_sync_plan_details(result.plan);
    exit_code = 0;
}

void SyncDirCMD::reg(CLI::App *parent)
{
    auto sync_dir_cmd = parent->add_subcommand("sync-dir", "sync local directory to server");
    sync_dir_cmd->add_option("--account", account, "your account name")->required();
    sync_dir_cmd->add_option("--remote_dir", remote_dir, "the remote directory path/id")->required();
    sync_dir_cmd->add_option("--local_dir", local_dir, "the local directory path")->required();
    sync_dir_cmd->add_option("--version", target_version, "target server version (default: latest)")->default_val("latest");
    sync_dir_cmd->add_flag("--force,!--no-force", force, "force update server directory (default: true)");
    sync_dir_cmd->add_flag("--dry-run", dry_run, "compute plan without modifying server");
    sync_dir_cmd->callback([this]() { callback(); });
}

void SyncDirCMD::callback()
{
    filesync::CONFIG cfg;
    auto err = cfg.load();
    if (err)
    {
        filesync::print_info(err.message());
        return;
    }

    filesync::LocalFileSystemAdapter local_fs;
    filesync::RemoteServerAdapter remote_server(cfg,account);
    sync_engine::SyncDirectoryCommand::Options opts{local_dir, remote_dir, force, dry_run, target_version};
    sync_engine::SyncDirectoryCommand cmd(local_fs, remote_server, opts);

    auto result = cmd.execute();
    common::print_info(common::string_format(
        "SyncDir %s (version=%s): create=%zu, update=%zu, delete=%zu, keep=%zu",
        result.applied ? "applied" : "dry-run",
        result.resulting_version.c_str(),
        result.plan.to_create.size(),
        result.plan.to_update.size(),
        result.plan.to_delete.size(),
        result.plan.to_keep.size()));
    print_sync_plan_details(result.plan);
    exit_code = 0;
}