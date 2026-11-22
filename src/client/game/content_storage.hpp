#pragma once

#include <utils/nt.hpp>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>

namespace content_storage
{
	struct cache
	{
		std::filesystem::path root;
		utils::nt::handle<> lock;
	};

	struct usage
	{
		std::filesystem::path root;
		std::optional<std::uint64_t> bytes;
		bool busy{};
	};

	cache open();
	usage inspect();
	void clear(const std::function<bool(const std::filesystem::path&, std::uint64_t)>& confirm);
}
