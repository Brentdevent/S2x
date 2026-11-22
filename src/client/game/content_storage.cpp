#include <std_include.hpp>
#include "content_storage.hpp"
#include "content.hpp"
#include "game.hpp"

#include <utils/cryptography.hpp>
#include <utils/download.hpp>
#include <utils/io.hpp>
#include <utils/string.hpp>

namespace content_storage
{
	namespace
	{
		namespace fs = std::filesystem;

		struct inventory
		{
			std::vector<fs::path> files;
			std::uint64_t bytes{};
		};

		utils::nt::handle<> lock_root(const fs::path& root, const bool exclusive)
		{
			const auto file = root / ".s2x-storage.lock";
			utils::download::check_path(file);
			const auto handle = CreateFileW(file.c_str(), GENERIC_READ, exclusive ? 0 : FILE_SHARE_READ, nullptr,
				OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
			if (handle != INVALID_HANDLE_VALUE)
			{
				return handle;
			}

			if (GetLastError() == ERROR_SHARING_VIOLATION)
			{
				return {};
			}

			throw std::runtime_error("Could not open the downloads folder. Check the drive and folder permissions.");
		}

		cache open_root(const fs::path& root, const bool exclusive)
		{
			utils::download::check_path(root);
			fs::create_directories(root);

			// An existing lock file can still be readable in a directory where we cannot create packages.
			const auto directory = CreateFileW(root.c_str(), FILE_LIST_DIRECTORY | FILE_ADD_FILE | FILE_ADD_SUBDIRECTORY,
				FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
				FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
			if (directory == INVALID_HANDLE_VALUE)
			{
				throw std::runtime_error("Could not write to the downloads folder. Check the drive and folder permissions.");
			}

			CloseHandle(directory);
			return {root, lock_root(root, exclusive)};
		}

		cache acquire(const bool exclusive)
		{
			// Multiplayer and Zombies share this binary, even before a mode is selected in the launcher.
			const auto binary = game::environment::get_binary_path(game::environment::mode::multiplayer);
			try
			{
				return open_root(binary.parent_path() / "s2x" / "content", exclusive);
			}
			catch (const std::runtime_error&)
			{
				return open_root(game::get_appdata_path() / "content", exclusive);
			}
		}

		inventory scan(const fs::path& root)
		{
			inventory result;
			const auto add_file = [&](const fs::path& path)
			{
				utils::download::check_path(path);
				if (fs::is_regular_file(path))
				{
					result.bytes += fs::file_size(path);
					result.files.push_back(path);
				}
			};

			for (const auto& entry : fs::directory_iterator(root))
			{
				const auto& folder = entry.path();
				const auto hash = utils::io::path_to_utf8(folder.filename());
				if (!content::valid_hash(hash))
				{
					continue;
				}

				utils::download::check_path(folder);
				if (!entry.is_directory())
				{
					continue;
				}

				const auto manifest = folder / "manifest.json";
				utils::download::check_path(manifest);
				add_file(folder / "manifest.json.part");
				if (!fs::is_regular_file(manifest) || fs::file_size(manifest) > content::max_manifest_size)
				{
					continue;
				}

				std::string data;
				if (!utils::io::read_file(manifest.wstring(), &data))
				{
					throw std::runtime_error("Could not read a cached download manifest.");
				}

				if (utils::string::to_lower(utils::cryptography::sha256::compute(data, true)) != hash)
				{
					continue;
				}

				std::vector<content::file> files;
				try
				{
					files = content::parse_manifest(data).files;
				}
				catch (const std::runtime_error&)
				{
					// A rejected manifest can itself be cleared, but owns no payload files.
				}

				for (const auto& asset : files)
				{
					auto path = folder / "files" / asset.path;
					add_file(path);
					path += ".part";
					add_file(path);
				}

				// Keep the manifest until last so cleanup can resume after interruption.
				add_file(folder / "approved");
				add_file(manifest);
			}

			return result;
		}
	}

	cache open()
	{
		auto result = acquire(false);
		if (!result.lock)
		{
			throw std::runtime_error("Server downloads are being cleared in the launcher. Try joining again when it finishes.");
		}

		return result;
	}

	usage inspect()
	{
		auto access = acquire(true);
		const auto busy = !access.lock;
		// Scan under a shared lock so opening Options does not block clients from joining.
		access.lock = {};
		access.lock = lock_root(access.root, false);
		if (access.lock)
		{
			try
			{
				return {access.root, scan(access.root).bytes, busy};
			}
			catch (const fs::filesystem_error&)
			{
				// A running client can finish or discard a partial transfer during the scan.
				if (!busy)
				{
					throw;
				}
			}
		}

		return {access.root, std::nullopt, true};
	}

	void clear(const std::function<bool(const fs::path&, std::uint64_t)>& confirm)
	{
		const auto access = acquire(true);
		if (!access.lock)
		{
			throw std::runtime_error("Close the game or the other launcher using these downloads and try again.");
		}

		const auto downloads = scan(access.root);
		if (downloads.files.empty() || !confirm(access.root, downloads.bytes))
		{
			return;
		}

		for (const auto& path : downloads.files)
		{
			utils::download::check_path(path);
			if (fs::remove(path))
			{
				auto parent = path.parent_path();
				while (parent != access.root && fs::is_empty(parent))
				{
					fs::remove(parent);
					parent = parent.parent_path();
				}
			}
		}
	}
}
