#pragma once

#include <utils/download.hpp>

#include <map>
#include <memory>
#include <vector>

namespace content
{
	struct package_source
	{
		std::string kind;
		std::string name;
		std::filesystem::path root;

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

	struct manifest
	{
		std::string json;
		std::string hash;
		std::uint64_t size{};
	};

	std::shared_ptr<std::FILE> open_original(const std::filesystem::path& path, file_stamp& stamp);

	manifest make_manifest(const package_source& source, const std::string& title,
		const std::vector<std::string>& modes, const file_index& previous, file_index& files,
		const utils::download::progress_callback& current);
}
