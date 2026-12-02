#pragma once

#include "content.hpp"

#include <utils/download.hpp>
#include <utils/nt.hpp>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace content_storage
{
	class file_hash_cache
	{
	public:
		static file_hash_cache load(const std::filesystem::path& folder);
		bool matches(const std::filesystem::path& path, const content::file& expected,
			const utils::download::progress_callback& progress);
		void save(const std::filesystem::path& folder) const;

	private:
		bool private_folder_{};
		std::set<std::string> stored_;
		std::set<std::string> verified_;
	};

	struct cache
	{
		std::filesystem::path root;
		utils::nt::handle<> lock;
	};

	using package_key = std::pair<const cache*, std::string_view>;

	struct usage
	{
		std::vector<std::filesystem::path> roots;
		std::optional<std::uint64_t> bytes;
		bool busy{};
		bool damaged{};
	};

	std::vector<cache> open();
	std::vector<utils::nt::handle<>> lock_packages(const std::vector<package_key>& packages, const std::atomic_bool& cancelled);
	utils::nt::handle<> lock_package(const cache& storage, const std::string& hash, const std::atomic_bool& cancelled);
	bool read_manifest(const std::filesystem::path& path, const std::string& hash, std::string& data);
	usage inspect();
	void clear(const std::function<bool(const std::vector<std::filesystem::path>&, std::uint64_t)>& confirm);
}
