// filesync.cpp : Defines the entry point for the application.
//
#include <http.h>
#include "filesync/filesync.h"
#include <locale.h>
#include "filesync/db_manager.h"
#include <nlohmann/json.hpp>
#ifdef __APPLE__
#include <TargetConditionals.h>
#endif
#if !defined(__APPLE__) || !TARGET_OS_IPHONE
#include <curl/curl.h>
#include <keychain/keychain.h>
#endif
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <unordered_set>
#include <assert.h>
#include <regex>
#include <filesync/cfg.h>
#include <filesync/server.h>
#include "boost/algorithm/string.hpp"
#include <boost/program_options.hpp>
using namespace nlohmann;
namespace po = boost::program_options;
namespace filesync
{
	std::string get_parent_dir(const char *filename)
	{
		std::cmatch m{};
		std::regex reg{".*[/\\\\]"};
		if (!std::regex_search(filename, m, reg))
		{
			EXCEPTION("impossible exception.");
		}
		if (m[0].str().size() == 1)
		{
			return m[0].str();
		}
		std::string p = m[0].str().substr(0, m[0].str().size() - 1);
		return p;
	}
	std::string trim_trailing_space(std::string str)
	{
		std::smatch m{};
		std::regex reg{".*\\S"};
		if (std::regex_search(str, m, reg))
			return m.str(0);
		else
			return std::string{};
	}

	std::string format_path(std::string str)
	{
		std::regex reg{"\\\\"};
		return std::regex_replace(str, reg, "/");
	}

	bool compare_md5(const char *a, const char *b)
	{
		if (a == NULL)
		{
			a = "";
		}
		if (b == NULL)
		{
			b = "";
		}
		return strcmp(trim_trailing_space(a).c_str(), trim_trailing_space(b).c_str()) == 0;
	}

	char *file_name(const char *path)
	{
		std::cmatch m{};
		std::regex reg{"[^/\\\\]*$"};
		assert(std::regex_search(path, m, reg));
		return common::strcpy(m[0].str().c_str());
	}
} // namespace filesync

void filesync::FileSync::on_file_downloaded(PATH full_path, std::string md5)
{
	common::print_info(common::string_format("on_file_downloaded:%s", full_path.string().c_str()));
}
void filesync::FileSync::on_file_uploaded(PATH full_path, std::string md5)
{
	common::print_info(common::string_format("on_file_uploaded:%s", full_path.string().c_str()));
	create_file_action *action = new create_file_action();
	action->is_hidden = false;
	auto relative_path = get_relative_path_by_fulllpath(full_path.string().c_str());
	action->location = common::strcpy(get_parent_dir(relative_path.c_str()).c_str());
	action->md5 = common::strcpy(md5.c_str());
	action->name = file_name(relative_path.c_str());
	this->committer->add_action(PATH(relative_path), action);
}
std::string filesync::FileSync::get_server_files(const filesync::CONFIG& cfg,const std::string& account, const std::string& path, const std::string& commit_id, const std::string &max_commit_id,const std::function<void(ServerFile &file)> callback)
{
	std::string url_path = common::string_format("/api/files?path=%s&commit_id=%s&max=%s", common::url_encode(path.c_str()).c_str(), commit_id.c_str(), max_commit_id.c_str());
	common::http_client c{cfg.server_ip.c_str(), common::string_format("%d", cfg.server_port).c_str(), url_path.c_str(),filesync::FileSync::getToken(account,cfg.debug_mode)};
	while (1)
	{
		c.GET();
		if (c.error)
			common::print_info(c.error.message());
		else
			break;
	}
	auto j = json::parse(c.resp_text);
	auto err = j["error"];
	if (!err.is_null())
	{
		return "http resp:" + err.get<std::string>();
	}
	auto data = j["data"];
	for (auto item : data)
	{
		std::string file_server_path = common::string_format("%s%s%s", path.c_str(), path == "/" ? "" : "/", item["name"].get<std::string>().c_str());
		ServerFile f;
		f.is_directory = strcmp(item["type"].get<std::string>().c_str(), "2") == 0;
		if (!item["md5"].is_null())
			f.md5 = item["md5"].get<std::string>();
		f.name = item["name"].get<std::string>();
		if (!item["size"].is_null())
			f.size = common::to_size_t(item["size"].get<std::string>());
		f.commit_id = item["commit_id"].get<std::string>();
		f.path = file_server_path;
		callback(f);
		if (f.is_directory)
		{
			auto error = get_server_files(cfg,account,f.path.c_str(), f.commit_id.c_str(), max_commit_id, callback);
			if (!error.empty())
			{
				return error;
			}
		}
	}
	return "";
}
filesync::FSConnectResult filesync::FileSync::connect(std::string serverip, std::string port)
{
start:
	FSConnectResult r;

	try
	{
		tcp_client tcp_client{serverip, port};
		if (!tcp_client.connect())
			throw common::exception("connect Web TCP Server failed");

		// connect web server
		XTCP::message msg;
		msg.msg_type = static_cast<int>(filesync::tcp::MsgType::Download_File);
		msg.addHeader({"token", get_token(account)});
		common::error err;
		XTCP::send_message(&tcp_client.xclient.session, msg, err);
		if (err)
		{
			throw common::exception(err.message());
		}
		XTCP::message reply;
		XTCP::read_message(&tcp_client.xclient.session, reply, err);
		if (err)
		{
			throw common::exception(err.message());
		}
		if (!reply)
		{
			throw common::exception("connection failed");
		}
		r.max_commit_id = reply.getHeaderValue<std::string>("max_commit_id");
		r.first_commit_id = reply.getHeaderValue<std::string>("first_commit_id");
		r.partition_id = reply.getHeaderValue<std::string>("partition_id");
		/* 	cfg.save();
			conf.init(cfg.debug_mode);
				if (!std::filesystem::exists(conf.db_path))
				{
					conf.commit_id.clear();
				} */
	}
	catch (const std::exception &e)
	{
		std::cout << e.what() << std::endl;
		int delay = 10000;
		std::cout << "reconnect in " << delay / 1000 << "s" << std::endl;
		std::this_thread::sleep_for(std::chrono::milliseconds(delay));
		goto start;
	}
	return r;
}
bool filesync::FileSync::sync_server()
{
	if (!this->need_sync_server)
	{
		// todo:uncomment this. filesync::print_info("Server have no changes.");
		return true;
	}
	std::vector<std::string> errs;
	auto u_files = this->db->get_files();
	auto files = u_files.get();
	for (int i = 0; i < files->count; i++)
	{
		const char *file_name = files->get_value("name", i);
		const char *md5 = files->get_value("md5", i);
		const char *local_md5 = files->get_value("local_md5", i);
		const char *is_deleted_str = files->get_value("is_deleted", i);
		const char *commit_id = files->get_value("commit_id", i);
		bool is_deleted = is_deleted_str[0] == '1';
		std::unique_ptr<char[]> full_path{get_full_path(file_name)};
		// std::cout << "sync_server>" << full_path.get() << std::endl;

		// struct File object
		File f = this->server_file(file_name, commit_id, md5 == NULL);
		if (f.server_path == "/")
		{
			continue;
		}
		if (!this->monitor_path(f.server_path))
		{
			common::print_debug(common::string_format("clearing Non-monitored path in db:%s", f.server_path.c_str()));
			this->db->delete_file_hard(f.server_path.c_str());
			continue;
		}
		// check if server has delete the file, if yes then delete the file locally, and hard delete the file from db
		if (is_deleted)
		{
			std::error_code err;
			if (std::filesystem::remove_all(full_path.get(), err) == -1)
			{ // return 0 if full_path not exists, return -1 on error.
				std::cout << err.message() << std::endl;
				std::string err = common::string_format("Failed to remove file:%s", full_path.get());
				std::cout << err << std::endl;
				errs.push_back(err);
			}
			else
			{
				this->db->delete_file_hard(file_name);
			}
			continue;
		}

		// check if it's a directory, if yes then create it.
		if (f.is_directory)
		{
			if (!compare_md5(DIRECTORY_MD5, local_md5))
			{
				if (std::filesystem::is_regular_file(full_path.get()))
				{
					common::print_info(common::string_format("there is already a file with path:%s", full_path.get()));
					return false;
				}
				if (!std::filesystem::exists(full_path.get()))
					assert(std::filesystem::create_directories(f.full_path));
				this->db->update_local_md5(f.server_path.c_str(), DIRECTORY_MD5);
			}
		}
		else
		{
			// check if the file has not been downloaded or the file is out of date, if it's in either case then download/re-download the file.
			if (local_md5 == NULL || !compare_md5(md5, local_md5))
			{
				bool has_downloaded = false;
				if (std::filesystem::exists(f.full_path))
				{
					auto file_md5 = common::file_md5(f.full_path.c_str());
					if (filesync::compare_md5(file_md5.c_str(), md5))
					{
						has_downloaded = true;
					}
				}
				if (has_downloaded)
				{
					this->db->update_local_md5(f.server_path.c_str(), md5);
				}
				else
				{
					common::error err = this->download_file(f.server_path, f.commit_id, f.full_path);
					if (err)
					{
						destroy_tcp_client();
						common::print_info(common::string_format("Downloading failed:%s", err.message()));
						errs.push_back(err.message());
					}
					else
					{
						this->db->update_local_md5(f.server_path.c_str(), md5);
					}
				}
			}
		}
	}
	this->need_sync_server = errs.size() != 0;
	return errs.size() == 0;
}
bool filesync::FileSync::sync_local_added_or_modified(const char *path)
{
	auto relative_path = this->get_relative_path_by_fulllpath(path);
	auto file_db = db->get_file(relative_path.c_str());

	// check if the path is need to be synced
	if (!this->monitor_path(relative_path))
	{
		common::print_debug(common::string_format("sync_local_added_or_modified->Skip Non-monitored path:%s", relative_path.c_str()));
		return true;
	}

	if (std::filesystem::exists(path))
	{
		if (std::filesystem::is_directory(path))
		{
			std::vector<std::string> files_cstr;
			common::find_files(path, files_cstr);
			for (std::string v : files_cstr)
			{
				if (!this->sync_local_added_or_modified(filesync::format_path(v.c_str()).c_str()))
				{
					return false;
				}
			}
			if (file_db.get()->count == 0)
			{
				filesync::create_directory_action *action = new filesync::create_directory_action();
				action->is_hidden = false;
				action->path = common::strcpy(relative_path.c_str());
				this->committer->add_action(filesync::PATH(relative_path), action);
			}
		}
		else
		{
			try
			{
				std::string md5;
				bool need_upload = false;
				if (file_db.get()->count == 0)
				{ // this is a added local file to be upload.
					md5 = common::file_md5(path);
					need_upload = true;
				}
				else
				{
					md5 = common::file_md5(path);
					const char *server_md5 = file_db.get()->get_value("md5");
					const char *local_md5 = file_db.get()->get_value("local_md5");
					if (!compare_md5(md5.c_str(), local_md5 ? local_md5 : server_md5))
					{ // this file has been modified locally.
						need_upload = true;
					}
				}
				if (need_upload)
				{
					auto file_size = std::filesystem::file_size(path);
					auto r = this->upload_file(std::shared_ptr<std::istream>{new std::ifstream(path, std::ios::binary)}, md5.c_str(), file_size, get_token(account));
					std::cout << "UPLOAD " << (r ? "OK" : "Failed") << " :" << path << std::endl;
					if (!r)
					{
						this->get_tcp_client()->xclient.session.close();
						return false;
					}
					else
					{
						on_file_uploaded(std::string(path), md5);
					}
				}
			}
			catch (const std::exception &e)
			{
				std::string err = common::string_format("%s", e.what());
				std::cout << err << std::endl;
			}
		}
	}
	return true;
}
bool filesync::FileSync::sync_local_deleted(const char *path)
{
	std::unique_ptr<filesync::sqlite_query_result> u_files;
	filesync::sqlite_query_result *files;

	u_files = this->db->get_files();
	files = u_files.get();
	// todo: change to the following commented code after fixed the bug that win_monitor can't get exact deleted path in callback
	/*if (path == NULL)
	{
		u_files = this->db->get_files();
		files = u_files.get();
	}
	else
	{
		auto relative_path = this->get_relative_path_by_fulllpath(path);
		u_files = this->db->get_file(relative_path.c_str());
		files = u_files.get();
	}*/

	for (int i = 0; i < files->count; i++)
	{
		const char *file_name = files->get_value("name", i);
		const char *md5 = files->get_value("md5", i);
		const char *local_md5 = files->get_value("local_md5", i);
		const char *is_deleted_str = files->get_value("is_deleted", i);
		const char *commit_id = files->get_value("commit_id", i);
		bool is_deleted = is_deleted_str[0] == '1';
		bool is_directory = md5 == NULL;
		auto full_path = get_full_path(file_name);
		auto relative_path = this->get_relative_path_by_fulllpath(full_path);
		if (relative_path == "/")
		{
			continue;
		}
		if (!this->monitor_path(relative_path))
		{
			common::print_debug(common::string_format("Skip Non-monitored path:%s", relative_path.c_str()));
			continue;
		}
		if (local_md5 && !std::filesystem::exists(full_path))
		{ // this file has been deleted locally.
			common::print_info(common::string_format("DELETE:%s", full_path));
			delete_by_path_action *action = new delete_by_path_action();
			action->commit_id = common::strcpy(commit_id);
			action->file_type = is_directory ? 2 : 1;
			action->path = common::strcpy(file_name);
			this->committer->add_action(filesync::PATH(relative_path), action);
		}
		delete[] (full_path);
	}
	return true;
}
bool filesync::FileSync::clear_synced_files(const char *path)
{
	std::vector<std::string> files;
	common::find_files(path, files, true, 1);
	for (std::string v : files)
	{
		v = format_path(v);
		auto relative_path = this->get_relative_path_by_fulllpath(v.c_str());
		auto file_db = db->get_file(relative_path.c_str());
		std::string md5 = common::file_md5(v.c_str());
		if (file_db.get()->count == 1)
		{
			const char *server_md5 = file_db.get()->get_value("md5");
			const char *local_md5 = file_db.get()->get_value("local_md5");
			if (compare_md5(md5.c_str(), server_md5))
			{
				this->db->update_local_md5(relative_path.c_str(), NULL);
				if (!std::filesystem::remove(v.c_str()))
				{
					throw common::exception(common::string_format("Failed to delete file %s", v.c_str()));
				}
			}
		}
	}

	std::vector<std::string> directories;
	common::find_files(path, directories, true, 2);
	for (std::string v : directories)
	{
		v = format_path(v);
		auto relative_path = this->get_relative_path_by_fulllpath(v.c_str());
		auto file_db = db->get_file(relative_path.c_str());
		if (file_db.get()->count == 1)
		{
			if (std::filesystem::is_empty(v))
			{
				this->db->update_local_md5(relative_path.c_str(), NULL);
				if (!std::filesystem::remove(v))
					throw common::exception(common::string_format("Failed to delete file %s", v.c_str()));
			}
		}
	}
	return true;
}
bool filesync::FileSync::upload_file(std::shared_ptr<std::istream> fs, const char *md5, long size, std::string token)
{
	bool upload_ok = false;
	filesync::ServerFile sf;
	std::shared_ptr<WebAPI> api = std::make_shared<WebAPI>(cfg.server_ip, common::string_format("%d", cfg.server_port), token, "");
	if (!api->get_file_info(md5, size, sf))
	{
		common::print_debug("Failed to get file info");
		return false;
	}
	if (sf.is_completed)
	{
		common::print_info("file already exists in server");
		return true;
	}
	else
	{
		std::shared_ptr<FS_CLIENT> client = get_FS_CLIENT(sf.ip, sf.port);
		std::shared_ptr<FileUploader2> uploader = std::make_shared<FileUploader2>(client);
		upload_ok = uploader->upload_file(sf, fs, md5, size, token);
	}
	return upload_ok;
}
bool filesync::FileSync::upload_file2(std::shared_ptr<std::istream> fs, const char *md5, long size, std::string token)
{
	XTCP::message reply;
	std::promise<common::error> promise;
	common::error err;
	XTCP::message msg;
	tcp_client *tcp_client = this->get_tcp_client();
	std::string url_path = common::string_format("/api/file-info?md5=%s&size=%d", md5, size);
	common::http_client c{this->cfg.server_ip.c_str(), common::string_format("%d", this->cfg.server_port).c_str(), url_path.c_str(), token};
	c.GET();
	if (c.error)
	{
		common::print_info(c.error.message());
		return false;
	}
	auto j = json::parse(c.resp_text);
	auto data = j["data"];
	if (!j["error"].is_null())
	{
		common::print_info(common::string_format("Failed to get file info from web server:%s", j["error"].get<std::string>().c_str()));
		return false;
	}
	else
	{
		// std::cout << "OK:" << path << " "  << std::endl;
	}
	// std::cout << data << std::endl;
	auto is_completed = data["is_completed"].get<std::string>();
	auto ip = data["ip"].get<std::string>();
	auto port = data["port"].get<std::string>();
	auto s_path = data["path"].get<std::string>();
	auto path = data["path"].get<std::string>();
	auto file_size = std::stoul(data["size"].get<std::string>());
	auto uploaded_size = std::stoul(data["uploaded_size"].get<std::string>());
	auto server_file_id = data["server_file_id"].get<std::string>();
	if (strcmp(is_completed.c_str(), "false") != 0)
	{
		std::cout << "WARNING:"
				  << "the file has already uploaded,skiping uploading." << std::endl;
		// this->on_file_uploaded(full_path, md5);
		return true;
	}
	msg.msg_type = static_cast<int>(filesync::tcp::MsgType::UploadFile);
	msg.addHeader({"path", path});
	msg.addHeader({"md5", md5});
	msg.addHeader({"file_size", file_size});
	msg.addHeader({"uploaded_size", uploaded_size});
	msg.addHeader({"server_file_id", server_file_id});
	msg.addHeader({TokenHeaderKey, token});
	msg.body_size = file_size - uploaded_size;
	XTCP::send_message(&tcp_client->xclient.session, msg, err);
	if (err)
	{
		common::print_info(common::string_format("UPLOAD failed %s", err.message()));
		return false;
	}
	if (uploaded_size > 0)
		fs->seekg(uploaded_size, std::ios_base::beg);
	if (!*fs)
	{
		common::print_info(common::string_format("abnormal file stream"));
		return false;
	}
	common::print_info(common::string_format("uploading file %s...", "unknown"));
	size_t written = 0;
	tcp_client->xclient.session.send_stream(
		fs, [&promise, &written, &msg](size_t written_size, XTCP::tcp_session *session, bool completed, common::error error, void *p)
		{
			written += written_size;
			auto percentage = (double)(written) / msg.body_size * 100;
			std::cout << common::string_format("\ruploading %d/%d bytes, %.2f%%", written, msg.body_size, percentage);
			if (error || completed)
			{
				promise.set_value(error);
			} },
		NULL);
	err = promise.get_future().get();
	if (err)
	{
		common::print_info(err.message());
		return false;
	}
	std::cout << std::endl;
	common::print_info(common::string_format("waiting for server replying..."));
	XTCP::read_message(&tcp_client->xclient.session, reply, err);
	if (err)
	{
		common::print_info(common::string_format("UPLOAD failed %s", err.message()));
		return false;
	}
	if (reply.msg_type == static_cast<int>(filesync::tcp::MsgType::Reply))
	{
		// this->on_file_uploaded(full_path, md5);
		return true;
	}
	else
	{
		filesync::print_info(common::string_format("invalid msg type."));
		return false;
	}
}
filesync::tcp_client *filesync::FileSync::get_tcp_client()
{
	if (!this->_tcp_client || this->_tcp_client->closed)
	{
		while (1)
		{
			// create the tcp client
			common::print_debug("creating a tcp client...");
			delete _tcp_client;
			// todo: make tcp server port configurable
			//_tcp_client = new filesync::tcp_client{cfg.server_ip, common::string_format("%d", 8008)};
			_tcp_client = new filesync::tcp_client{this->cfg.server_ip.c_str(), common::string_format("%d", 8008)};
			if (!_tcp_client->connect())
			{
				common::print_info("connect server failed,connecting in 10s");
				std::this_thread::sleep_for(std::chrono::seconds(10));
				continue;
			}
			else
			{
				break;
			}
		}
	}
	return this->_tcp_client;
}
void filesync::FileSync::destroy_tcp_client()
{
	common::print_debug("destroying tcp client.");
	delete _tcp_client;
	_tcp_client = NULL;
};
bool filesync::FileSync::monitor_path(PATH path)
{
	static const std::unordered_set<std::string> ignored_extensions = {
		".tmp", ".swp", ".part", ".crdownload", ".bak"
	};
	static const std::unordered_set<std::string> ignored_filenames = {
		".ds_store", "thumbs.db"
	};
	std::filesystem::path fs_path(path.string());
	if (!std::filesystem::is_directory(fs_path))
	{
		std::string fname = fs_path.filename().string();
		std::transform(fname.begin(), fname.end(), fname.begin(), [](unsigned char ch) { return std::tolower(ch); });
		if (ignored_filenames.count(fname) > 0)
		{
			return false;
		}
		if (fs_path.has_extension())
		{
			std::string ext = fs_path.extension().string();
			std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char ch) { return std::tolower(ch); });
			if (ignored_extensions.count(ext) > 0)
			{
				return false;
			}
		}
	}
	for (auto v : this->conf.monitor_paths)
	{
		if (path.string().find(v.string(), 0) == 0)
		{
			if (path.size() > v.size())
			{
				auto c = path.string().c_str()[v.size()];
				if ('\\' != c && '/' != c)
				{
					return false;
				}
			}
			return true;
		}
	}
	return false;
}
common::error filesync::FileSync::download_file(std::string server_path, std::string commit_id, std::string save_path)
{
	std::string token = get_token(account);
	std::unique_ptr<IWebAPI> api = std::make_unique<WebAPI>(cfg.server_ip, common::string_format("%d", cfg.server_port), token, "");
	filesync::ServerFile sf;
	int res = api->get_file(server_path, commit_id, sf);
	if (!res)
	{
		return "Failed to get file info";
	}
	if (!sf.is_completed)
	{
		return "the file doesn't exist in server";
	}
	std::shared_ptr<FS_CLIENT> client = get_FS_CLIENT(sf.ip, sf.port);
	size_t written = 0;
	auto receiveCB = [&](int size)
	{
		written += size;
		std::cout << written << "/" << sf.size << " " << (written * 10000 / sf.size) / (double)100 << "%" << std::endl;
	};
	std::unique_ptr<IFileDownloader> downloader = std::make_unique<FileDownloader2>(client, receiveCB);
	std::error_code ec;
	std::string tmp_dir = this->conf.get_tmp_dir(ec);
	if (ec)
	{
		return ec.message();
	}
	std::string tmp_path = (std::filesystem::path(tmp_dir) / trim_trailing_space(sf.md5)).string();
	int success = downloader->download_file(server_path, commit_id, tmp_path, token);
	std::cout << "DOWNLOAD " << (success ? "succeeded" : "failed") << std::endl;
	if (!success)
	{
		return "FAILED";
	}
	try
	{
		common::makedir(filesync::get_parent_dir(save_path.c_str()));
		common::movebycmd(tmp_path, save_path);
	}
	catch (std::filesystem::filesystem_error &e)
	{
		return common::string_format("failed to rename the file with error:%s", e.what());
	}
	this->on_file_downloaded(save_path, sf.md5);
	return NULL;
}
common::error filesync::FileSync::download_file2(std::string server_path, std::string commit_id, std::string save_path)
{
	tcp_client *tcp_client = this->get_tcp_client();
	std::string url_path = common::string_format("/api/file?path=%s&commit_id=%s", common::url_encode(server_path.c_str()).c_str(), commit_id.c_str());
	common::http_client c{this->cfg.server_ip.c_str(), common::string_format("%d", this->cfg.server_port).c_str(), url_path.c_str(), get_token(account)};
	c.GET();
	if (c.error)
	{
		return c.error;
	}
	auto j = json::parse(c.resp_text);
	auto data = j["data"];
	if (!j["error"].is_null())
	{
		return j["error"].get<std::string>();
	}
	auto ip = data["Ip"];
	auto port = data["Port"];
	auto path = data["Path"];
	auto md5 = data["Md5"];
	size_t size = data["Size"].get<std::size_t>();

	XTCP::message msg;
	msg.msg_type = static_cast<int>(filesync::tcp::MsgType::Download_File);
	msg.addHeader({"path", path.get<std::string>()});
	msg.addHeader({TokenHeaderKey, get_token(account)});
	common::error err;
	XTCP::send_message(&tcp_client->xclient.session, msg, err);
	if (err)
	{
		return common::string_format("DOWNLOAD failed %s", err.message());
	}
	XTCP::message reply;
	XTCP::read_message(&tcp_client->xclient.session, reply, err);
	if (err)
	{
		return common::string_format("DOWNLOAD failed %s", err.message());
	}
	if (!reply)
	{
		return "file server have no response";
	}
	std::error_code ec;
	std::string tmp_dir = this->conf.get_tmp_dir(ec);
	if (ec)
	{
		return ec.message();
	}
	std::string tmp_path = (std::filesystem::path(tmp_dir) / trim_trailing_space(md5.get<std::string>())).string();
	std::shared_ptr<std::ofstream> os{new std::ofstream{tmp_path, std::ios_base::binary}};
	if (os->bad())
	{
		return common::string_format("failed to create a file named %s", tmp_path.c_str());
	}
	common::print_debug(common::string_format("temporary file:%s", tmp_path.c_str()));
	std::promise<common::error> dl_promise;
	size_t written{0};
	common::print_info(common::string_format("Downloading %s", save_path.c_str()));
	tcp_client->xclient.session.receive_stream(
		os, reply.body_size, [&written, &reply, &dl_promise](size_t read_size, XTCP::tcp_session *session, bool completed, common::error error, void *p)
		{
			written += read_size;
			auto percentage = (double)(written) / reply.body_size * 100;
			std::cout << common::string_format("\rreceived %d/%d bytes, %.2f%%", written, reply.body_size, percentage);
			if (completed || error)
			{
				dl_promise.set_value(error);
				std::cout << '\n';
			} },
		NULL);
	err = dl_promise.get_future().get();
	if (err)
	{
		return common::string_format("DOWNLOAD failed %s", err.message());
	}
	os->flush();
	os->close();
	if (!filesync::compare_md5(common::file_md5(tmp_path.c_str()).c_str(), md5.get<std::string>().c_str()))
	{
		auto err = common::string_format("Download a file with wrong MD5,deleting it...");
		common::print_info(err);
		if (!std::filesystem::remove(tmp_path))
		{
			filesync::print_info(common::string_format("WARNING!failed to delete the temp file %s", tmp_path.c_str()));
		}
		return err;
	}
	try
	{
		common::makedir(filesync::get_parent_dir(save_path.c_str()));
		common::movebycmd(tmp_path, save_path);
	}
	catch (std::filesystem::filesystem_error &e)
	{
		return common::string_format("failed to rename the file with error:%s", e.what());
	}
	this->on_file_downloaded(save_path, md5.get<std::string>());
	return NULL;
}
/*
bool filesync::FileSync::download_file(File &file)
{
	tcp_client *tcp_client = this->get_tcp_client();
	std::string url_path = common::string_format("/api/file?path=%s&commit_id=%s", url_encode(file.server_path.c_str()).c_str(), file.commit_id.c_str());
	char *token = filesync::get_token();
	common::http_client c{this->cfg.server_ip.c_str(), common::string_format("%d", this->cfg.server_port).c_str(), url_path.c_str(), token};
	c.GET();
	delete[](token);
	if (!c.error.empty())
	{
		return false;
	}
	auto j = json::parse(c.resp_text);
	auto err = j["error"];
	auto data = j["data"];
	if (!err.is_null())
	{
		print_info(common::string_format("%s", err.get<std::string>().c_str()));
		return false;
	}
	auto ip = data["Ip"];
	auto port = data["Port"];
	auto s_path = data["Path"];
	auto md5 = data["Md5"];
	size_t size = data["Size"].get<std::size_t>();
	auto db_file = this->db->get_file(file.server_path.c_str());
	assert(db_file.get()->count > 0);
	bool is_downloaded = false;

	if (std::filesystem::exists(file.full_path) && compare_md5(md5.get<std::string>().c_str(), common::file_md5(file.full_path.c_str()).c_str()))
	{
		is_downloaded = true;
	}
	else
	{
		XTCP::message msg;
		msg.msg_type = static_cast<int>(filesync::tcp::MsgType::Download_File);
		msg.addHeader({"path", s_path.get<std::string>()});
		token = filesync::get_token();
		msg.addHeader({TokenHeaderKey, token});
		delete[](token);
		XTCP::send_message(&tcp_client->xclient.session, msg, NULL);
		XTCP::message reply;
		XTCP::read_message(&tcp_client->xclient.session, reply, NULL);
		if (!reply)
		{
			return false;
		}
		std::promise<bool> promise;
		std::future<bool> future = promise.get_future();
		std::error_code ec;
		std::string tmp_dir = this->conf.get_tmp_dir(ec);
		if (ec)
		{
			common::print_info(ec.message());
			return false;
		}
		std::string tmp_path = (std::filesystem::path(tmp_dir) / trim_trailing_space(md5.get<std::string>())).string();
		std::shared_ptr<std::ofstream> os{new std::ofstream{tmp_path, std::ios_base::binary}};
		if (os->bad())
		{
			filesync::print_info(common::string_format("failed to create a file named %s", tmp_path.c_str()));
			return false;
		}
		filesync::print_info(common::string_format("Downloading file %s", file.server_path.c_str()));
		common::print_debug(common::string_format("temporary file:%s", tmp_path.c_str()));
		std::promise<bool> dl_promise;
		tcp_client->xclient.session.receive_stream(
			os, reply.body_size, [&dl_promise](size_t read_size, XTCP::tcp_session *session, bool completed, const char *error, void *p) {
				if (completed)
				{
					dl_promise.set_value(true);
				}
				else if (error)
				{
					common::print_info(error);
					dl_promise.set_value(false);
				}
			},
			NULL);
		if (!dl_promise.get_future().get())
		{
			return false;
		}
		os->flush();
		os->close();
		if (!filesync::compare_md5(common::file_md5(tmp_path.c_str()).c_str(), md5.get<std::string>().c_str()))
		{
			filesync::print_info(common::string_format("Download a file with wrong MD5,deleting it...", file.server_path.c_str()));
			if (!std::filesystem::remove(tmp_path))
			{
				filesync::print_info(common::string_format("WARNING!failed to delete the temp file %s", tmp_path.c_str()));
			}
			return false;
		}
		try
		{
			std::filesystem::rename(tmp_path, file.full_path);
		}
		catch (std::filesystem::filesystem_error &e)
		{
			filesync::print_info(common::string_format("failed to rename the file with error:%s", e.what()));
		}
		is_downloaded = true;
	}
	if (is_downloaded)
	{
		filesync::print_info(common::string_format("downloaded file:%s", file.full_path.c_str()));
		this->db->update_local_md5(file.server_path.c_str(), md5.get<std::string>().c_str());
	}
	return is_downloaded;
}w
*/
std::vector<filesync::File> filesync::FileSync::get_server_files(std::string path, std::string commit_id, std::string max_commit_id, bool *ok)
{
	std::vector<filesync::File> files;
	std::cout << path << std::endl;
	std::string url_path = common::string_format("/api/files?path=%s&commit_id=%s&max=%s", common::url_encode(this->relative_to_server_path(path).string().c_str()).c_str(), commit_id.c_str(), max_commit_id.c_str());

	common::http_client c{this->cfg.server_ip.c_str(), common::string_format("%d", this->cfg.server_port).c_str(), url_path.c_str(), get_token(account)};
	while (1)
	{
		c.GET();
		if (c.error)
			common::print_info(c.error.message());
		else
			break;
	}
	auto j = json::parse(c.resp_text);
	auto err = j["error"];
	if (!err.is_null())
	{
		std::cout << err << std::endl;
		*ok = false;
		return files;
	}
	auto data = j["data"];
	for (auto item : data)
	{
		std::string file_server_path = common::string_format("%s%s%s", path.c_str(), path == "/" ? "" : "/", item["name"].get<std::string>().c_str());
		filesync::File f;
		f = this->server_file(file_server_path, item["commit_id"], strcmp(item["type"].get<std::string>().c_str(), "2") == 0);
		if (f.is_directory)
		{
			this->get_server_files(f.relative_path.c_str(), f.commit_id.c_str(), max_commit_id, ok);
			if (!ok)
			{
				return files;
			}
		}
		std::string md5{};
		if (!f.is_directory)
		{
			md5 = item["md5"].get<std::string>().c_str();
		}
		print_info(common::string_format("server file:%s", f.server_path.c_str()));
		this->db->add_file(f.server_path.c_str(), md5.c_str(), f.commit_id.c_str());
	}
	*ok = true;
	return files;
}
bool filesync::FileSync::get_all_server_files(int times)
{
	if (times < 0)
	{
		return false;
	}
	this->need_sync_server = true;
	if (!this->conf.commit_id.empty())
	{
		return true;
	}
	bool all_ok = true;
	for (const auto& mp : this->conf.monitor_paths)
	{
		const std::string dir_path = mp.string();
		bool ok = false;
		auto it = this->conf.monitor_path_commit_ids.find(dir_path);
		if (it == this->conf.monitor_path_commit_ids.end() || it->second.empty())
		{
			filesync::print_info("Error: commit_id is missing for monitor_path: " + dir_path);
			return false;
		}
		const std::string& dir_commit_id = it->second;
		auto files = this->get_server_files(dir_path, dir_commit_id.c_str(), this->conf.max_commit_id.c_str(), &ok);
		std::cout << "get_server_files(" << dir_path << ") returned:" << ok << std::endl;
		if (!ok)
		{
			all_ok = false;
		}
	}
	if (!all_ok)
	{
		return get_all_server_files(times - 1);
	}
	if (this->conf.commit_id.empty())
	{
		this->conf.commit_id = this->conf.max_commit_id;
		this->conf.save();
	}
	return true;
}
void filesync::FileSync::save_change(json change, const char *commit_id)
{
	std::string id = change["Id"].get<std::string>();
	int change_type = change["ChangeType"].get<int>();
	std::string path = change["Path"].get<std::string>();
	std::string source_path = change["Source_Path"].get<std::string>();
	if (!this->monitor_path(path) && !this->monitor_path(source_path))
	{
		return;
	}
	std::string md5;
	if (!change["Md5"].is_null())
	{
		md5 = change["Md5"].get<std::string>();
	}
	switch (change_type)
	{
	case 1: // add
	case 6: // modified
		this->db->add_file(path.c_str(), md5.c_str(), commit_id);
		break;
	case 2: // delete
		this->db->delete_file(path.c_str());
		break;
	case 3: // move
	case 4: // rename
		if (this->monitor_path(path))
		{
			this->db->move(source_path.c_str(), path.c_str(), commit_id);
			// need call add_file in case the source_path is not recorded
			this->db->add_file(path.c_str(), md5.c_str(), commit_id);
		}
		else
		{
			this->db->delete_file(source_path.c_str());
		}
		break;
	case 5: // copy
		if (this->monitor_path(path))
		{
			this->db->copy(source_path.c_str(), path.c_str(), commit_id);
		}
		break;
	default:
		EXCEPTION("unknown change type.");
		break;
	}
	this->need_sync_server = true;
}
common::error filesync::FileSync::check_sync_path()
{
	common::error err;
	if (this->conf.sync_path.string().empty())
	{
		err = common::error{"please configure the path of sync location"};
	}
	else if (!std::filesystem::is_directory(conf.sync_path.string()))
	{
		err = common::error{common::string_format("not found the path or it is not a directory:%s", conf.sync_path.string().c_str())};
	}
	// whatever is wrong, should delete the db file.
	if (err)
	{
		conf.deleteFile();
		return err;
	}
	// If the db file does not exist, the commit id shoud be empty in partition config file.
	if (!std::filesystem::exists(conf.db_path))
	{
		conf.commit_id = "";
		conf.save();
	}
	assert(this->monitor == NULL);
#ifdef __linux__
	this->monitor = new common::monitor::linux_monitor();
#elif _WIN32
	this->monitor = new common::monitor::win_monitor(this->conf.sync_path.string());
#elif defined(__APPLE__) && !TARGET_OS_IPHONE
	this->monitor = new common::monitor::darwin_monitor();
#else
#warning "Monitor not supported on this platform"
#endif
	monitor->watch(this->conf.sync_path.string());
	monitor->read_async(&filesync::FileSync::monitor_cb, this);
	return err;
}
bool filesync::FileSync::get_file_changes()
{
start:
	logger->debug("checking server changes");
	std::string url_path = common::string_format("/api/commit/changes?commit_id=%s", this->conf.commit_id.c_str());
	common::http_client c{this->cfg.server_ip.c_str(), common::string_format("%d", this->cfg.server_port).c_str(), url_path.c_str(), get_token(account)};
	c.GET();
	if (c.error || c.resp_status != 200)
	{
		print_info("http get failed");
		std::this_thread::sleep_for(std::chrono::milliseconds(5000));
		return false;
	}
	auto j = json::parse(c.resp_text);
	auto err = j["error"];
	auto data = j["data"];
	if (!err.is_null())
	{
		print_info(common::string_format("%s", err.get<std::string>().c_str()));
		return false;
	}
	if (data.is_null())
	{
		// std::cout << "WARNING:"
		//		  << "not got file changes." << std::endl;
		this->conf.max_commit_id = this->conf.commit_id;
		this->conf.save();
		return true;
	}
	std::string commit_id = data["Commit_id"].get<std::string>();
	print_info(common::string_format("change id:%s", commit_id.c_str()));
	for (auto change : data["Changes"])
	{
		this->save_change(change, commit_id.c_str());
	}
	this->conf.commit_id = commit_id;
	this->conf.save();
	goto start;
}

void filesync::FileSync::print()
{
	std::cout << "the files pending sync:" << std::endl;
	for (auto &f : this->files)
	{
		if (f.status == FileStatus::Added || f.status == FileStatus::Modified)
			std::cout << f.relative_path << std::endl;
	}
}

filesync::FileSync::FileSync(char *server_location, CONFIG cfg)
{
	if(strcmp(server_location,"/"))
	throw std::invalid_argument("invalid server_location");
	this->cfg = cfg;
	this->server_location = server_location;
	this->logger =getLogger();
	this->db = new filesync::db_manager{this->logger};
	this->committer = new ChangeCommitter(cfg.server_ip, cfg.server_port, *logger);
	this->monitor = NULL;
	this->_tcp_client = NULL;
	this->corret_path_sepatator(this->server_location);
}
filesync::FileSync::~FileSync()
{
	delete (this->committer);
	delete[] (this->server_location);
	delete (this->monitor);
	delete this->_tcp_client;
	delete this->db;

	this->committer = NULL;
	this->server_location = NULL;
	this->monitor = NULL;

	for (auto i : this->files_map)
	{
		delete[] (i.first);
	}

	while (auto local_change = this->get_local_file_change())
	{
		delete (local_change);
	}
}

void filesync::FileSync::corret_path_sepatator(char *path)
{
	std::replace(path, path + strlen(path), '\\', '/');
}
std::string filesync::FileSync::get_relative_path_by_fulllpath(const char *c_path)
{
	PATH path = std::string(c_path);
	size_t len = conf.sync_path.size(), result_path_len = path.string().size() - len;
	if (result_path_len == 0)
	{
		return "/";
	}
	char *buf = new char[result_path_len + 1];
	if (memcmp(path.string().c_str(), conf.sync_path.string().c_str(), len) == 0)
	{
		memcpy(buf, path.string().c_str() + len, result_path_len);
		buf[result_path_len] = '\0';
		std::string path = buf;
		delete[] buf;
		return path;
	}
	else
	{
		delete[] (buf);
		return std::string{};
	}
}
char *filesync::FileSync::get_full_path(const char *path)
{
	if (std::string(path) == "/")
		return common::strcpy(conf.sync_path.string().c_str());
	int size = conf.sync_path.string().size() + strlen(path);
	char *full_path = new char[size + 1];
	memcpy(full_path, conf.sync_path.string().c_str(), conf.sync_path.string().size());
	memcpy(full_path + conf.sync_path.string().size(), path, strlen(path));
	full_path[size] = '\0';
	return full_path;
}
std::filesystem::path filesync::FileSync::relative_to_server_path(std::string relative_path)
{
	return std::filesystem::path(this->server_location) / relative_path;
}
#if !defined(__APPLE__) || !TARGET_OS_IPHONE
namespace
{
	struct OAuthConfig
	{
		std::string client_id     = "FILESYNC_MOBILE";
		std::string auth_url      = "https://id.swish-cloud.com/oauth2/auth";
		std::string token_url     = "https://id.swish-cloud.com/oauth2/token";
		std::string redirect_uri  = "https://id.swish-cloud.com/.approvalnativeapp";
		std::string scope         = "offline";

		std::string keychain_pkg  = "com.swish-cloud.filesync";
		std::string keychain_svc  = "oauth_refresh_token";
		std::string keychain_user = "default_user";
	};

	std::string base64url_encode(const unsigned char* data, size_t len)
	{
		std::string b64(((len + 2) / 3) * 4, '\0');
		int encoded_len = EVP_EncodeBlock(
			reinterpret_cast<unsigned char*>(&b64[0]), data, static_cast<int>(len));
		b64.resize(encoded_len);

		std::replace(b64.begin(), b64.end(), '+', '-');
		std::replace(b64.begin(), b64.end(), '/', '_');
		b64.erase(std::remove(b64.begin(), b64.end(), '='), b64.end());
		return b64;
	}

	std::pair<std::string, std::string> generate_pkce_pair()
	{
		unsigned char rand_bytes[32];
		RAND_bytes(rand_bytes, sizeof(rand_bytes));
		std::string code_verifier = base64url_encode(rand_bytes, sizeof(rand_bytes));

		unsigned char hash[EVP_MAX_MD_SIZE];
		unsigned int hash_len = 0;
		EVP_Digest(code_verifier.data(), code_verifier.size(), hash, &hash_len, EVP_sha256(), nullptr);
		std::string code_challenge = base64url_encode(hash, hash_len);

		return {code_verifier, code_challenge};
	}

	class ITokenStorage
	{
	public:
		virtual ~ITokenStorage() = default;
		virtual bool save(const OAuthConfig& cfg, const std::string& token) = 0;
		virtual std::string load(const OAuthConfig& cfg) = 0;
		virtual void remove(const OAuthConfig& cfg) = 0;
	};

	class KeychainTokenStorage final : public ITokenStorage
	{
	public:
		bool save(const OAuthConfig& cfg, const std::string& token) override
		{
			const std::string key = make_key(cfg);
			if (has_cached_ && cached_key_ == key && cached_token_ == token)
			{
				return true;
			}
			keychain::Error err;
			keychain::setPassword(cfg.keychain_pkg, cfg.keychain_svc, cfg.keychain_user, token, err);
			if (err)
			{
				std::cerr << "[Keychain] Failed to save token: " << err.message << "\n";
				return false;
			}
			cached_key_ = key;
			cached_token_ = token;
			has_cached_ = true;
			return true;
		}

		std::string load(const OAuthConfig& cfg) override
		{
			const std::string key = make_key(cfg);
			if (has_cached_ && cached_key_ == key)
			{
				return cached_token_;
			}
			keychain::Error err;
			std::string token = keychain::getPassword(cfg.keychain_pkg, cfg.keychain_svc, cfg.keychain_user, err);
			if (err)
			{
				return "";
			}
			cached_key_ = key;
			cached_token_ = token;
			has_cached_ = true;
			return token;
		}

		void remove(const OAuthConfig& cfg) override
		{
			if (has_cached_ && cached_key_ == make_key(cfg))
			{
				has_cached_ = false;
				cached_token_.clear();
				cached_key_.clear();
			}
			keychain::Error err;
			keychain::deletePassword(cfg.keychain_pkg, cfg.keychain_svc, cfg.keychain_user, err);
		}

	private:
		static std::string make_key(const OAuthConfig& cfg)
		{
			return cfg.keychain_pkg + '\0' + cfg.keychain_svc + '\0' + cfg.keychain_user;
		}

		bool has_cached_ = false;
		std::string cached_key_;
		std::string cached_token_;
	};

	class FileTokenStorage final : public ITokenStorage
	{
	public:
		bool save(const OAuthConfig& cfg, const std::string& token) override
		{
			const auto path = token_file_path(cfg);
			std::error_code ec;
			if (path.has_parent_path())
			{
				std::filesystem::create_directories(path.parent_path(), ec);
			}
			std::ofstream out(path, std::ios::trunc);
			if (!out)
			{
				std::cerr << "[FileTokenStorage] Failed to save token to: " << path << "\n";
				return false;
			}
			out << token;
			return static_cast<bool>(out);
		}

		std::string load(const OAuthConfig& cfg) override
		{
			const auto path = token_file_path(cfg);
			std::ifstream in(path);
			if (!in)
			{
				return "";
			}
			std::string token{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
			return token;
		}

		void remove(const OAuthConfig& cfg) override
		{
			std::error_code ec;
			std::filesystem::remove(token_file_path(cfg), ec);
		}

	private:
		static std::filesystem::path token_file_path(const OAuthConfig& cfg)
		{
			return std::filesystem::path(filesync::datapath) / ("refresh_token-" + cfg.keychain_user);
		}
	};

	ITokenStorage& get_token_storage()
	{
		static KeychainTokenStorage keychain_storage;
		static FileTokenStorage file_storage;
		const char* server_env = std::getenv("SERVER");
		if (server_env != nullptr && std::string(server_env) == "1")
		{
			return file_storage;
		}
		return keychain_storage;
	}

	bool save_refresh_token(const OAuthConfig& cfg, const std::string& token)
	{
		return get_token_storage().save(cfg, token);
	}

	std::string load_refresh_token(const OAuthConfig& cfg)
	{
		return get_token_storage().load(cfg);
	}

	void delete_refresh_token(const OAuthConfig& cfg)
	{
		get_token_storage().remove(cfg);
	}

	size_t curl_write_cb(void* contents, size_t size, size_t nmemb, std::string* output)
	{
		output->append(static_cast<char*>(contents), size * nmemb);
		return size * nmemb;
	}

	std::string url_encode(CURL* curl, const std::string& value)
	{
		char* escaped = curl_easy_escape(curl, value.c_str(), static_cast<int>(value.size()));
		if (!escaped) return "";
		std::string result(escaped);
		curl_free(escaped);
		return result;
	}

	std::string http_post_form(const std::string& url, const std::string& post_fields)
	{
		CURL* curl = curl_easy_init();
		std::string response;
		if (!curl) return "";

		curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
		curl_easy_setopt(curl, CURLOPT_POSTFIELDS, post_fields.c_str());
		curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
		curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);

		CURLcode res = curl_easy_perform(curl);
		if (res != CURLE_OK)
		{
			std::cerr << "[HTTP] Request failed: " << curl_easy_strerror(res) << "\n";
		}
		curl_easy_cleanup(curl);
		return response;
	}

	void open_browser(const std::string& url)
	{
#if defined(_WIN32)
		std::string cmd = "start \"\" \"" + url + "\"";
#elif defined(__APPLE__)
		std::string cmd = "open \"" + url + "\"";
#else
		std::string cmd = "xdg-open \"" + url + "\"";
#endif
		std::system(cmd.c_str());
	}

	std::string prompt_user_for_code(const std::string& full_auth_url)
	{
		std::cout << "\nOpening your browser to sign in...\n"
				  << "If it does not open automatically, copy and open this URL:\n\n"
				  << full_auth_url << "\n\n";

		open_browser(full_auth_url);

		std::string code;
		std::cout << "After signing in, paste the authorization code here and press Enter:\n> ";
		std::getline(std::cin, code);

		size_t first = code.find_first_not_of(" \t\r\n");
		if (first == std::string::npos) return "";
		size_t last = code.find_last_not_of(" \t\r\n");
		return code.substr(first, last - first + 1);
	}

	bool process_token_response(const OAuthConfig& cfg, const std::string& raw_json, std::string& out_access_token)
	{
		try
		{
			json j = json::parse(raw_json);
			if (j.contains("error"))
			{
				std::cerr << "[OAuth Error] " << j.value("error", "") << ": "
						  << j.value("error_description", "") << "\n";
				return false;
			}

			if (!j.contains("access_token"))
			{
				std::cerr << "[OAuth Error] Response missing access_token.\n";
				return false;
			}

			out_access_token = j["access_token"].get<std::string>();

			if (j.contains("refresh_token") && !j["refresh_token"].is_null())
			{
				save_refresh_token(cfg, j["refresh_token"].get<std::string>());
			}
			return true;
		}
		catch (const std::exception& e)
		{
			std::cerr << "[JSON Parse Error] " << e.what() << "\nRaw response: " << raw_json << "\n";
			return false;
		}
	}

	bool exchange_code_for_tokens(
		const OAuthConfig& cfg,
		const std::string& auth_code,
		const std::string& code_verifier,
		std::string& out_access_token)
	{
		CURL* curl = curl_easy_init();
		if (!curl) return false;

		std::string payload =
			"grant_type=authorization_code"
			"&client_id=" + url_encode(curl, cfg.client_id) +
			"&code=" + url_encode(curl, auth_code) +
			"&redirect_uri=" + url_encode(curl, cfg.redirect_uri) +
			"&code_verifier=" + url_encode(curl, code_verifier);

		curl_easy_cleanup(curl);

		std::string response = http_post_form(cfg.token_url, payload);
		return process_token_response(cfg, response, out_access_token);
	}

	bool refresh_tokens(
		const OAuthConfig& cfg,
		const std::string& refresh_token,
		std::string& out_access_token)
	{
		CURL* curl = curl_easy_init();
		if (!curl) return false;

		std::string payload =
			"grant_type=refresh_token"
			"&client_id=" + url_encode(curl, cfg.client_id) +
			"&refresh_token=" + url_encode(curl, refresh_token);

		curl_easy_cleanup(curl);

		std::string response = http_post_form(cfg.token_url, payload);
		return process_token_response(cfg, response, out_access_token);
	}

	std::string get_valid_access_token(const OAuthConfig& cfg, bool interactive = true)
	{
		std::string access_token;

		std::string saved_refresh = load_refresh_token(cfg);
		if (!saved_refresh.empty())
		{
			if (refresh_tokens(cfg, saved_refresh, access_token))
			{
				return access_token;
			}
			std::cout << "Saved session expired or revoked.\n";
			delete_refresh_token(cfg);
		}

		if (!interactive)
		{
			std::cerr << "No valid saved session. Please run 'login' first.\n";
			return "";
		}

		auto [code_verifier, code_challenge] = generate_pkce_pair();

		unsigned char state_bytes[16];
		RAND_bytes(state_bytes, sizeof(state_bytes));
		std::string state = base64url_encode(state_bytes, sizeof(state_bytes));

		CURL* curl = curl_easy_init();
		std::string full_auth_url =
			cfg.auth_url +
			"?response_type=code"
			"&client_id=" + url_encode(curl, cfg.client_id) +
			"&redirect_uri=" + url_encode(curl, cfg.redirect_uri) +
			"&scope=" + url_encode(curl, cfg.scope) +
			"&state=" + url_encode(curl, state) +
			"&code_challenge=" + url_encode(curl, code_challenge) +
			"&code_challenge_method=S256";
		curl_easy_cleanup(curl);

		std::string auth_code = prompt_user_for_code(full_auth_url);
		if (auth_code.empty())
		{
			std::cerr << "No authorization code entered.\n";
			return "";
		}

		if (exchange_code_for_tokens(cfg, auth_code, code_verifier, access_token))
		{
			return access_token;
		}

		return "";
	}
}
#endif

std::string filesync::FileSync::getToken(const std::string& account, bool debugMode, bool interactive){
#if defined(__APPLE__) && TARGET_OS_IPHONE
	(void)account;
	(void)debugMode;
	return "";
#else
	curl_global_init(CURL_GLOBAL_DEFAULT);

	OAuthConfig config;
	if (debugMode)
	{
		config.auth_url     = "https://192.168.1.1:8010/oauth2/auth";
		config.token_url    = "https://192.168.1.1:8010/oauth2/token";
		config.redirect_uri = "https://192.168.1.1:11109/.approvalnativeapp";
	}
	else
	{
		config.auth_url     = "https://id.swish-cloud.com/oauth2/auth";
		config.token_url    = "https://id.swish-cloud.com/oauth2/token";
		config.redirect_uri = "https://id.swish-cloud.com/.approvalnativeapp";
	}
	if (account.empty())
	{
		throw std::invalid_argument("acount is empty");
	}

	std::string access_token = get_valid_access_token(config, interactive);
	curl_global_cleanup();
	return access_token;
#endif
}
std::string filesync::FileSync::get_token(const std::string& account)
{
	return getToken(account,this->cfg.debug_mode,!this->non_interactive);
}
std::shared_ptr<FS_CLIENT> filesync::FileSync::get_FS_CLIENT(const std::string &serverIP, const int &serverPort)
{
	if (fs_client)
	{
		return fs_client;
	}
	fs_client = std::make_shared<FS_CLIENT>(serverIP, serverPort, getServerId());
	if (!fs_client->login())
	{
		std::cout << "login failed" << std::endl;
		fs_client.reset();
	}
	return fs_client;
}
filesync::File filesync::FileSync::local_file(std::string full_path, bool is_directory)
{
	auto f = filesync::File();
	f.full_path = full_path;
	f.is_directory = is_directory;
	f.relative_path = this->get_relative_path_by_fulllpath(full_path.c_str());
	f.server_path = this->relative_to_server_path(f.relative_path.c_str()).string();
	return f;
}
filesync::File filesync::FileSync::server_file(std::string server_path, std::string commit_id, bool is_directory)
{
	auto f = filesync::File();
	auto full_path = this->get_full_path(server_path.c_str());
	f.full_path = full_path;
	delete[] full_path;
	f.is_directory = is_directory;
	auto relative_path = this->get_relative_path_by_fulllpath(f.full_path.c_str());
	f.relative_path = relative_path;
	f.server_path = server_path;
	f.commit_id = commit_id;

	if (f.commit_id.empty())
	{
		throw_exception("commit_id not provided.");
	}

	return f;
}
void filesync::throw_exception(std::string err)
{
	auto str = common::string_format("EXCEPTION:%s", err.c_str());
	EXCEPTION(str);
}
void filesync::FileSync::monitor_cb(common::monitor::change *c, void *obj)
{
	auto filesync = (filesync::FileSync *)obj;
	std::replace(c->path.begin(), c->path.end(), '\\', '/');
	std::cout << "Entered the callback:" << c->path << std::endl;
	filesync->add_local_file_change(c);
}
void filesync::FileSync::add_local_file_change(common::monitor::change *change)
{
	std::lock_guard<std::mutex> guard(_local_file_changes_mutex);
	std::queue<common::monitor::change *> changes;
	changes.swap(_local_file_changes);
	while (!changes.empty())
	{
		auto *i = changes.front();
		changes.pop();
		if (i->path != change->path)
		{
			this->_local_file_changes.push(i);
		}
		else
		{
			delete i;
		}
	}
	this->_local_file_changes.push(change);
}
common::monitor::change *filesync::FileSync::get_local_file_change()
{
	std::lock_guard<std::mutex> guard(_local_file_changes_mutex);
	if (this->_local_file_changes.empty())
	{
		return NULL;
	}
	auto change = this->_local_file_changes.front();
	this->_local_file_changes.pop();
	return change;
}