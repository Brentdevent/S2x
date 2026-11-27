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
			fs::path root;
			std::vector<fs::path> files;
			std::uint64_t bytes{};
			bool damaged{};

			void add_file(const fs::path& path)
			{
				utils::download::check_path(path);
				if (fs::is_regular_file(path))
				{
					bytes += fs::file_size(path);
					files.push_back(path);
				}
			}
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

		cache open_root(const fs::path& folder, const bool exclusive)
		{
			const auto root = utils::download::check_path(folder);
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
			return {folder, lock_root(root, exclusive)};
		}

		fs::path game_cache_root()
		{
			// Multiplayer and Zombies share this binary, even before a mode is selected in the launcher.
			const auto binary = game::environment::get_binary_path(game::environment::mode::multiplayer);
			return binary.parent_path() / "s2x" / "content";
		}

		cache acquire(const bool exclusive)
		{
			try
			{
				return open_root(game_cache_root(), exclusive);
			}
			catch (const std::runtime_error&)
			{
				return open_root(game::get_appdata_path() / "content", exclusive);
			}
		}

		std::vector<cache> open_managed_caches(const bool exclusive)
		{
			std::vector<cache> stores;
			stores.push_back(acquire(exclusive));
			const auto preferred = game_cache_root();
			const auto other = stores.front().root == preferred ? game::get_appdata_path() / "content" : preferred;

			fs::path root;
			try
			{
				root = utils::download::check_path(other);
			}
			catch (const std::runtime_error&)
			{
				// A linked game folder is one reason downloads use AppData.
				return stores;
			}

			std::error_code error;
			if (fs::equivalent(root, stores.front().root, error))
			{
				return stores;
			}

			for (fs::directory_iterator it(root, error), end; !error && it != end; it.increment(error))
			{
				if (!content::valid_hash(utils::io::path_to_utf8(it->path().filename())))
				{
					continue;
				}

				try
				{
					auto lock = lock_root(root, exclusive);
					if (lock || exclusive)
					{
						stores.push_back({other, std::move(lock)});
					}
				}
				catch (const std::runtime_error&)
				{
					if (exclusive)
					{
						throw;
					}
				}

				break;
			}

			return stores;
		}

		inventory scan(const fs::path& root)
		{
			inventory result{root};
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
				const auto approval = folder / "approved";
				result.add_file(folder / "manifest.json.part");
				result.add_file(folder / "approved.part");
				const auto first_file = result.files.size();
				const auto files_root = folder / "files";

				std::string data;
				const auto verified = read_manifest(manifest, hash, data);

				// Either copy must match the package hash before it can establish ownership.
				if (verified || read_manifest(approval, hash, data))
				{
					std::vector<content::file> files;
					try
					{
						files = content::parse_manifest(data).files;
					}
					catch (const std::runtime_error&)
					{
						// A rejected manifest could never have installed any payload files.
						result.damaged = true;
					}

					std::unordered_set<std::string> partials;
					for (const auto& asset : files)
					{
						auto path = asset.path_in(files_root);
						result.add_file(path);
						path += ".part";
						result.add_file(path);

						if (partials.insert(asset.hash).second)
						{
							result.add_file(asset.partial_path(folder));
						}
					}
				}

				// Keep the manifest until last so cleanup can resume after interruption.
				result.add_file(approval);
				result.add_file(manifest);
				if (!verified && result.files.size() != first_file)
				{
					result.damaged = true;
				}
			}

			return result;
		}
	}

	std::vector<cache> open()
	{
		auto stores = open_managed_caches(false);
		if (!stores.front().lock)
		{
			throw std::runtime_error("Server downloads are being cleared in the launcher. Try joining again when it finishes.");
		}

		// Mounted search paths must support the same long filenames as the download worker.
		for (auto& store : stores)
		{
			store.root = utils::io::extended_path(store.root);
		}

		return stores;
	}

	utils::nt::handle<> lock_package(const cache& storage, const std::string& hash, const std::atomic_bool& cancelled)
	{
		// A byte in the existing cache lock represents a hash prefix. A collision just makes
		// two unrelated packages wait. Closing this handle releases only this writer's lock.
		const auto offset = std::stoul(hash.substr(0, 8), nullptr, 16);
		const auto handle = ReOpenFile(storage.lock, GENERIC_READ, FILE_SHARE_READ, 0);
		if (handle == INVALID_HANDLE_VALUE)
		{
			throw std::runtime_error("Could not open the download lock.");
		}

		utils::nt::handle<> file{handle};
		while (!cancelled)
		{
			if (LockFile(file, offset, 0, 1, 0))
			{
				return file;
			}

			if (GetLastError() != ERROR_LOCK_VIOLATION)
			{
				throw std::runtime_error("Could not lock the downloaded package.");
			}

			std::this_thread::sleep_for(50ms);
		}

		return {};
	}

	bool read_manifest(const fs::path& path, const std::string& hash, std::string& data)
	{
		data.clear();
		const auto file = utils::download::check_path(path);
		if (!fs::is_regular_file(file) || fs::file_size(file) > content::max_manifest_size)
		{
			return false;
		}

		if (!utils::io::read_file(file, &data, content::max_manifest_size))
		{
			throw std::runtime_error("Could not read a cached download manifest.");
		}

		if (utils::string::to_lower(utils::cryptography::sha256::compute(data, true)) == hash)
		{
			return true;
		}

		data.clear();
		return false;
	}

	usage inspect()
	{
		auto stores = open_managed_caches(true);
		usage result{{}, 0};

		// Release all exclusive probes before scanning so clients can keep joining.
		for (auto& store : stores)
		{
			result.roots.push_back(store.root);
			result.busy |= !store.lock;
			store.lock = {};
			store.lock = lock_root(utils::io::extended_path(store.root), false);
		}

		for (const auto& store : stores)
		{
			if (!store.lock)
			{
				result.busy = true;
				result.bytes.reset();
				continue;
			}

			try
			{
				const auto downloads = scan(utils::io::extended_path(store.root));
				result.damaged |= downloads.damaged;
				if (result.bytes)
				{
					*result.bytes += downloads.bytes;
				}
			}
			catch (const fs::filesystem_error&)
			{
				// A running client can finish or discard a partial transfer during the scan.
				if (!result.busy)
				{
					throw;
				}

				result.bytes.reset();
			}
		}

		return result;
	}

	void clear(const std::function<bool(const std::vector<fs::path>&, std::uint64_t)>& confirm)
	{
		const auto stores = open_managed_caches(true);
		std::vector<inventory> downloads;
		std::vector<fs::path> folders;
		std::uint64_t bytes{};
		for (const auto& store : stores)
		{
			if (!store.lock)
			{
				throw std::runtime_error("Close the game or the other launcher using these downloads and try again.");
			}

			auto listing = scan(utils::io::extended_path(store.root));
			if (!listing.files.empty())
			{
				bytes += listing.bytes;
				folders.push_back(store.root);
				downloads.push_back(std::move(listing));
			}
		}

		if (downloads.empty() || !confirm(folders, bytes))
		{
			return;
		}

		for (const auto& download : downloads)
		{
			for (const auto& path : download.files)
			{
				utils::download::check_path(path);
				if (!fs::remove(path))
				{
					continue;
				}

				auto parent = path.parent_path();
				while (parent != download.root && fs::is_empty(parent))
				{
					fs::remove(parent);
					parent = parent.parent_path();
				}
			}
		}
	}
}
