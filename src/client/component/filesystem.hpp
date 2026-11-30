#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace filesystem
{
	std::string read_file(const std::string& path);

	bool read_file(
		const std::string& path,
		std::string* data,
		std::string* real_path = nullptr,
		std::size_t max_size = std::string::npos
	);

	bool find_file(
		const std::string& path,
		std::string* real_path
	);

	bool exists(const std::string& path);

	void register_path(const std::filesystem::path& path);
	void unregister_path(const std::filesystem::path& path);

	const std::vector<std::filesystem::path>& get_base_search_paths();
	std::vector<std::filesystem::path> get_search_paths();
	std::vector<std::filesystem::path> get_search_paths_rev();
}
