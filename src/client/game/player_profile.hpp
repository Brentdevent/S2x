#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace player_profile
{
	const std::string& name();
	const std::filesystem::path& user_directory();
	bool read_user_file(const std::string& name, std::string* data);
	bool write_user_file(const std::string& name, const std::string& data);
	bool can_upload_design(const std::filesystem::path& relative);
	void delete_design_file(const std::filesystem::path& relative);
	void reserve();

	// Launcher selection is saved separately from the profile's stats. An explicit
	// -profile overrides it; selection cannot change after the game starts.
	std::vector<std::string> list();
	void select(const std::string& name);
	void create(const std::string& name);
	std::string relaunch_arguments();
}
