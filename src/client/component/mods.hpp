#pragma once

#include <rapidjson/fwd.h>
#include <string>
#include <vector>
#include <filesystem>
#include <functional>

namespace mods
{
	struct mod_info
	{
		bool valid{};
		bool supports_mp{ true };
		bool supports_zm{ true };
		std::string name;
		std::string description;
		std::string author;
		std::string version;
		std::string mode{ "mp, zm" };
	};

	std::filesystem::path get_mod_path(const std::string& name);
	std::string get_loaded_mod();
	bool is_loaded(const std::string& name);
	std::filesystem::path get_loaded_mod_path();
	std::string get_loaded_metadata_hash();
	bool is_changing();

	bool activate(const std::string& name, const std::filesystem::path& path,
		const std::function<void()>& on_loaded);

	std::vector<std::string> get_mod_list();
	mod_info get_mod_info(const std::string& name);
	mod_info get_mod_info(const std::string& name, const std::filesystem::path& path);

	void on_mod_changed(const std::function<void(const rapidjson::Value*)>& callback);
	void load(const std::string& name);
	void unload();
}
