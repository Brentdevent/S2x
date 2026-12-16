#pragma once

#include "content.hpp"

#include <utils/dds.hpp>
#include <utils/download.hpp>

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace content
{
	struct package_source
	{
		std::string kind;
		std::string name;
		std::vector<std::filesystem::path> directories;
		std::optional<std::string> mounted_metadata_hash;

		bool operator==(const package_source&) const = default;
	};

	struct file_stamp
	{
		std::uint64_t size{};
		std::uint64_t id{};
		std::int64_t changed{};
		std::int64_t written{};
		std::uint32_t volume{};

		bool operator==(const file_stamp&) const = default;
	};

	struct file_version
	{
		file_stamp stamp;
		std::string hash;
	};

	using file_index = std::map<std::filesystem::path, file_version>;
	using mirror_paths = std::map<std::string, std::string>;

	std::string encode_mirror_paths(const mirror_paths& paths);
	mirror_paths parse_mirror_paths(const std::string& data);
	std::string mirror_file_path(const mirror_paths& paths, const std::string& kind,
		const std::string& name, const std::string& path);

	struct manifest
	{
		std::string json;
		std::string hash;
		std::uint64_t download_size{};
		std::unordered_set<std::string> file_hashes;
	};

	std::shared_ptr<std::FILE> open_original(const std::filesystem::path& path, file_stamp& stamp,
		std::filesystem::path* resolved = nullptr);
	std::array<std::string_view, 6> map_zone_names(std::string_view zone);
	bool is_map_zone(std::string_view zone, std::string_view map);
	bool is_stock_map_zone(std::string_view zone);
	bool is_map_metadata_source(const std::filesystem::path& directory, const std::string& map);
	std::filesystem::path find_map_preview(const std::string& map, const std::vector<std::filesystem::path>& directories);
	utils::dds::image read_map_preview(std::FILE* file, std::uint64_t size, std::string* hash = nullptr);
	file parse_map_preview(const std::string& map, std::string_view offer);
	file prepare_map_preview(const package_source& source, const file_index& previous, file_index& files, mirror_paths* paths);

	std::filesystem::path find_map_cinematic(const std::string& map, const std::vector<std::filesystem::path>& directories);
	std::filesystem::path map_file_path(const std::filesystem::path& directory, const std::string& filename);

	manifest make_manifest(const package_source& source, const std::string& title,
		const std::vector<std::string>& modes, const file_index& previous, file_index& files,
		const utils::download::progress_callback& current, mirror_paths* paths = nullptr);
}
