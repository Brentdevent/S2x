#pragma once

#include <utils/nt.hpp>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace content_storage
{
	struct cache
	{
		std::filesystem::path root;
		utils::nt::handle<> lock;
	};

	struct usage
	{
		std::vector<std::filesystem::path> roots;
		std::optional<std::uint64_t> bytes;
		bool busy{};
		bool damaged{};
	};

	std::vector<cache> open();
	utils::nt::handle<> lock_package(const cache& storage, const std::string& hash, const std::atomic_bool& cancelled);
	bool read_manifest(const std::filesystem::path& path, const std::string& hash, std::string& data);
	usage inspect();
	void clear(const std::function<bool(const std::vector<std::filesystem::path>&, std::uint64_t)>& confirm);
}
