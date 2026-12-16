#pragma once

#include "nt.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <stdexcept>
#include <string>

namespace utils::download
{
	constexpr std::size_t max_base_url_size = 512;

	using progress_callback = std::function<bool(std::uint64_t)>;
	using log_callback = std::function<void(const std::string&)>;

	struct unavailable : std::runtime_error
	{
		enum class cause
		{
			content,
			connection,
		};

		explicit unavailable(const std::string& message, const cause why = cause::content)
			: std::runtime_error(message), reason(why)
		{
		}

		cause reason;
	};

	std::string resolve_base_url(std::string url, const std::string& game_address = {});

	// Returns the absolute Win32 path after checking it and its parents for reparse points.
	std::filesystem::path check_path(const std::filesystem::path& path);
	std::filesystem::path check_open_path(HANDLE handle, const std::filesystem::path& path);

	std::string file_hash(std::FILE* file, const progress_callback& progress);
	std::string file_hash(const std::filesystem::path& path, const progress_callback& progress = {});
	bool matches(const std::filesystem::path& path, std::uint64_t size, const std::string& hash,
		const progress_callback& progress = {});

	void write_file(const std::filesystem::path& destination, const std::string& data);
	// On exFAT the returned handle pins the verified bytes until the caller finishes checking the package.
	nt::handle<> copy_file(const std::filesystem::path& source, const std::filesystem::path& destination,
		std::uint64_t size, const std::string& hash, const progress_callback& progress);

	// A partial path allows exact-size payloads to resume. Manifests use size as an upper bound.
	// Each file gets at most three attempts and must match the complete SHA-256 before installation.
	nt::handle<> fetch(const std::string& url, const std::filesystem::path& path, std::uint64_t size,
		const std::string& hash, bool exact_size, std::uint32_t allowed_private_ip,
		const progress_callback& progress, const std::filesystem::path& partial = {}, const log_callback& log = {});
}
