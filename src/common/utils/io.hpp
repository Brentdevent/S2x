#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace utils::io
{
	std::filesystem::path extended_path(const std::filesystem::path& path);
	std::string path_to_utf8(const std::filesystem::path& path);
	std::filesystem::path path_from_utf8(const std::string& path);

	bool remove_file(const std::filesystem::path& file);
	bool move_file(const std::filesystem::path& src, const std::filesystem::path& target);
	bool file_exists(const std::string& file);
	bool write_file(const std::string& file, const std::string& data, bool append = false);
	bool read_file(const std::filesystem::path& file, std::string* data, std::size_t max_size = std::string::npos);
	std::string read_file(const std::filesystem::path& file);
	size_t file_size(const std::string& file);
	bool create_directory(const std::filesystem::path& directory);
	bool directory_exists(const std::filesystem::path& directory);
	bool directory_is_empty(const std::filesystem::path& directory);
	void copy_folder(const std::filesystem::path& src, const std::filesystem::path& target);

	bool file_exists(const std::wstring& file);
	bool write_file(const std::wstring& file, const std::string& data, bool append = false);
	std::size_t file_size(const std::wstring& file);

	std::vector<std::filesystem::path> list_files(const std::filesystem::path& directory, bool recursive = false);
}
