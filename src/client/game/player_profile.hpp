#pragma once

#include <filesystem>
#include <optional>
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
	const std::optional<std::string>& selected_name();
	std::vector<std::string> list();

	// A choice applies to this launch. Return whether it was saved for future launches.
	bool select(const std::string& name);
	bool create(const std::string& name);
	std::string relaunch_arguments();
}
