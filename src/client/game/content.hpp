#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace content
{
	inline constexpr char protocol_version[] = "1";

	constexpr std::size_t max_manifest_size = 1024 * 1024;
	// Scripts are read in full, and arena text shares the native UI arena buffer.
	constexpr std::size_t max_script_size = 16 * 1024 * 1024;
	constexpr std::size_t max_arena_size = 0x18000;
	constexpr std::uint64_t max_package_size = 32ull * 1024 * 1024 * 1024;

	struct file
	{
		std::string path;
		std::string hash;
		std::uint64_t size{};

		std::filesystem::path path_in(const std::filesystem::path& root) const
		{
			return (root / path).make_preferred();
		}

		std::filesystem::path partial_path(const std::filesystem::path& package_folder) const
		{
			return package_folder / (hash + ".part");
		}
	};

	struct package
	{
		std::string kind;
		std::string name;
		std::string title;
		std::vector<file> files;
		std::uint64_t size{};
		std::vector<std::string> modes;
	};

	bool valid_name(std::string_view name);
	std::string display_title(const std::string& title, const std::string& fallback);
	bool valid_map_for_mode(std::string_view name, std::string_view mode);
	std::string map_id_for_mode(std::string_view name, std::string_view mode);
	bool valid_hash(std::string_view hash);

	package parse_manifest(const std::string& data);
	package parse_manifest(const std::string& data, const std::string& kind, const std::string& name,
		const std::string& mode);
	void check_cached_directory(const std::filesystem::path& root, const std::vector<file>& files);
}
