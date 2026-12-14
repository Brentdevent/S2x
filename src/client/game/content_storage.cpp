#include <std_include.hpp>
#include "content_storage.hpp"
#include "content_manifest.hpp"
#include "game.hpp"

#include <utils/cryptography.hpp>
#include <utils/download.hpp>
#include <utils/finally.hpp>
#include <utils/io.hpp>
#include <utils/string.hpp>

#include <Aclapi.h>
#include <winioctl.h>
#include <format>
#include <io.h>

namespace content_storage
{
	namespace
	{
		namespace fs = std::filesystem;

		constexpr char hash_cache_name[] = "verified.hashes";

		fs::path hash_record_path(const fs::path& package, const bool private_folder)
		{
			if (private_folder)
			{
				return package / hash_cache_name;
			}

			// Only the verification record belongs in the user's profile when the game folder is shared.
			const auto hash = package.filename();
			return content::valid_hash(utils::io::path_to_utf8(hash))
				? game::get_appdata_path() / "verified-downloads" / hash : fs::path{};
		}

		void remove_profile_hash_record(const fs::path& package)
		{
			try
			{
				const auto path = hash_record_path(package, false);
				if (!path.empty())
				{
					utils::io::remove_file(utils::download::check_path(path));
					utils::io::remove_file(utils::download::check_path(path.native() + L".part"));
				}
			}
			catch (const std::runtime_error&)
			{
				// An unavailable profile must not prevent clearing the downloaded files.
			}
		}

		bool is_local_drive(const fs::path& directory)
		{
			if (!directory.is_absolute())
			{
				return false;
			}

			const auto drive = GetDriveTypeW(directory.root_path().c_str());
			return drive == DRIVE_FIXED || drive == DRIVE_REMOVABLE;
		}

		bool is_ntfs(const HANDLE file)
		{
			DWORD flags{};
			wchar_t filesystem[32]{};
			return GetVolumeInformationByHandleW(file, nullptr, 0, nullptr, nullptr, &flags, filesystem, ARRAYSIZE(filesystem))
				&& (flags & FILE_PERSISTENT_ACLS) && std::wstring_view(filesystem) == L"NTFS";
		}

		std::string journal_version(const HANDLE file, const std::uint64_t id, const bool establish)
		{
			USN usn{};
			DWORD size{};
			if (establish)
			{
				// End any coalesced writes. The next edit must get a new USN even if another reader stays open.
				if (!DeviceIoControl(file, FSCTL_WRITE_USN_CLOSE_RECORD, nullptr, 0, &usn, sizeof(usn), &size, nullptr)
					|| size != sizeof(usn))
				{
					return {};
				}
			}
			else
			{
				struct
				{
					USN_RECORD_V2 record;
					wchar_t filename[MAX_PATH];
				} output{};
				if (!DeviceIoControl(file, FSCTL_READ_FILE_USN_DATA, nullptr, 0, &output, sizeof(output), &size, nullptr)
					|| size < offsetof(USN_RECORD_V2, FileName) || output.record.MajorVersion != 2
					|| output.record.FileReferenceNumber != id)
				{
					return {};
				}

				usn = output.record.Usn;
			}

			// USNs belong to a particular journal. A recreated journal invalidates an earlier verification.
			USN_JOURNAL_DATA_V0 journal{};
			if (usn <= 0 || !DeviceIoControl(file, FSCTL_QUERY_USN_JOURNAL, nullptr, 0, &journal, sizeof(journal), &size, nullptr)
				|| size < sizeof(journal) || !journal.UsnJournalID || usn < journal.LowestValidUsn || usn >= journal.NextUsn)
			{
				return {};
			}

			return std::format(" {} {}", journal.UsnJournalID, usn);
		}

		bool trusted_writer(PSID sid, PSID user)
		{
			// TrustedInstaller owns standard ancestors such as the system drive and Program Files.
			static const auto installer = []
			{
				SID_IDENTIFIER_AUTHORITY authority = SECURITY_NT_AUTHORITY;
				PSID result{};
				AllocateAndInitializeSid(&authority, 6, SECURITY_SERVICE_ID_BASE_RID, SECURITY_TRUSTED_INSTALLER_RID1,
					SECURITY_TRUSTED_INSTALLER_RID2, SECURITY_TRUSTED_INSTALLER_RID3, SECURITY_TRUSTED_INSTALLER_RID4,
					SECURITY_TRUSTED_INSTALLER_RID5, 0, 0, &result);
				return std::shared_ptr<void>(result, FreeSid);
			}();

			return sid && (EqualSid(sid, user) || IsWellKnownSid(sid, WinLocalSystemSid)
				|| IsWellKnownSid(sid, WinBuiltinAdministratorsSid) || (installer && EqualSid(sid, installer.get())));
		}

		bool private_access(const HANDLE handle, PSID user, const DWORD writes)
		{
			PSID owner{};
			PACL acl{};
			PSECURITY_DESCRIPTOR security{};
			if (GetSecurityInfo(handle, SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
				&owner, nullptr, &acl, nullptr, &security) != ERROR_SUCCESS)
			{
				return false;
			}

			const auto cleanup = utils::finally([&] { LocalFree(security); });
			if (!acl || !trusted_writer(owner, user))
			{
				return false;
			}

			for (DWORD i = 0; i < acl->AceCount; ++i)
			{
				void* entry{};
				if (!GetAce(acl, i, &entry))
				{
					return false;
				}

				auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(entry);
				if ((ace->Header.AceFlags & INHERIT_ONLY_ACE) || ace->Header.AceType == ACCESS_DENIED_ACE_TYPE)
				{
					continue;
				}

				if (ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE)
				{
					return false;
				}

				// OWNER RIGHTS refers to the owner checked above.
				if ((ace->Mask & writes) && !IsWellKnownSid(&ace->SidStart, WinCreatorOwnerRightsSid)
					&& !trusted_writer(&ace->SidStart, user))
				{
					return false;
				}
			}

			return true;
		}

		bool is_private_ntfs_path(const fs::path& path, const HANDLE file = nullptr)
		{
			// Strip the extended path prefix so parent_path() stops at the drive root.
			auto directory = fs::path(utils::io::extended_path(path).native().substr(4));
			if (!is_local_drive(directory))
			{
				return false;
			}

			alignas(TOKEN_USER) BYTE token[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
			DWORD length{};
			if (!GetTokenInformation(GetCurrentProcessToken(), TokenUser, token, sizeof(token), &length))
			{
				return false;
			}

			const auto user = reinterpret_cast<TOKEN_USER*>(token)->User.Sid;
			constexpr DWORD replace = DELETE | WRITE_DAC | WRITE_OWNER | FILE_DELETE_CHILD | FILE_WRITE_ATTRIBUTES
				| GENERIC_ALL | GENERIC_WRITE;
			constexpr DWORD writes = replace | FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA;
			if (file && !private_access(file, user, writes))
			{
				return false;
			}

			// Check ancestors too: a writable parent can replace a protected child. The drive root
			// commonly allows creating unrelated directories, which cannot replace this existing path.
			if (file)
			{
				directory = directory.parent_path();
			}

			const auto root_path = directory.root_path();
			for (;; directory = directory.parent_path())
			{
				const bool root = directory == root_path;
				const auto handle = CreateFileW(utils::io::extended_path(directory).c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES,
					FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
					FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
				if (handle == INVALID_HANDLE_VALUE)
				{
					return false;
				}

				const utils::nt::handle<> parent{handle};
				if (!private_access(parent, user, root ? replace : writes))
				{
					return false;
				}

				if (root)
				{
					return is_ntfs(file ? file : handle);
				}
			}
		}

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
				result.add_file(folder / hash_cache_name);
				result.add_file(folder / "verified.hashes.part");
				const auto first_file = result.files.size();
				const auto files_root = folder / "files";

				std::string data;
				const auto verified = read_manifest(manifest, hash, data);

				// Either copy must match the package hash before it can establish ownership.
				if (verified || read_manifest(approval, hash, data))
				{
					content::package parsed;
					try
					{
						parsed = content::parse_manifest(data);
					}
					catch (const std::runtime_error&)
					{
						// A rejected manifest could never have installed any payload files.
						result.damaged = true;
					}

					if (parsed.kind == "map")
					{
						result.add_file(folder / "preview.dds");
						result.add_file(folder / "preview.dds.part");
					}

					std::unordered_set<std::string> partials;
					for (const auto& asset : parsed.files)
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

	file_hash_cache file_hash_cache::load(const fs::path& folder)
	{
		file_hash_cache cache;
		try
		{
			cache.private_folder_ = is_private_ntfs_path(utils::download::check_path(folder));
			const auto path = hash_record_path(folder, cache.private_folder_);
			if (path.empty())
			{
				return cache;
			}

			content::file_stamp stamp;
			const auto file = content::open_original(path, stamp);
			const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file.get())));
			if (stamp.size > content::max_manifest_size || !is_private_ntfs_path(path, handle))
			{
				return cache;
			}

			std::string data(static_cast<std::size_t>(stamp.size), '\0');
			if (std::fread(data.data(), 1, data.size(), file.get()) != data.size())
			{
				return cache;
			}

			std::istringstream input(std::move(data));
			for (std::string line; std::getline(input, line);)
			{
				cache.stored_.insert(std::move(line));
			}
		}
		catch (const std::runtime_error&)
		{
			// The files can still be verified without the optional hash cache.
		}

		return cache;
	}

	bool file_hash_cache::matches(const fs::path& path, const content::file& expected,
		const utils::download::progress_callback& progress)
	{
		if (progress && !progress(0))
		{
			throw std::runtime_error("Download cancelled.");
		}

		content::file_stamp stamp;
		std::shared_ptr<std::FILE> file;
		try
		{
			file = content::open_original(path, stamp);
		}
		catch (const std::runtime_error&)
		{
			return utils::download::matches(path, expected.size, expected.hash, progress);
		}

		if (stamp.size != expected.size)
		{
			return false;
		}

		if (!stamp.id || !stamp.volume || !stamp.changed || !stamp.written)
		{
			return utils::download::file_hash(file.get(), progress) == expected.hash;
		}

		// Compare the manifest hash and the identity of the same write-locked handle we would hash.
		const auto identity = std::format("{} {} {} {} {} {}", expected.hash, stamp.volume, stamp.id,
			stamp.size, stamp.changed, stamp.written);
		const auto handle = reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(file.get())));
		const bool shared = !private_folder_ || !is_private_ntfs_path(path, handle);
		auto record = identity;
		if (shared)
		{
			const auto directory = fs::path(utils::io::extended_path(path).native().substr(4));
			const auto version = is_local_drive(directory) && is_ntfs(handle) ? journal_version(handle, stamp.id, false) : "";
			if (version.empty())
			{
				return utils::download::file_hash(file.get(), progress) == expected.hash;
			}

			record += version;
		}

		if (!stored_.contains(record) && !verified_.contains(record))
		{
			if (utils::download::file_hash(file.get(), progress) != expected.hash)
			{
				return false;
			}

			if (shared)
			{
				const auto version = journal_version(handle, stamp.id, true);
				if (version.empty())
				{
					return true;
				}

				record = identity + version;
			}
		}

		verified_.insert(std::move(record));
		return true;
	}

	void file_hash_cache::save(const fs::path& folder) const
	{
		if (verified_ == stored_)
		{
			return;
		}

		std::string data;
		for (const auto& record : verified_)
		{
			data += record + '\n';
		}

		try
		{
			const auto path = hash_record_path(folder, private_folder_);
			if (path.empty())
			{
				return;
			}

			const auto parent = utils::download::check_path(path.parent_path());
			fs::create_directories(parent);
			if (is_private_ntfs_path(parent))
			{
				utils::download::write_file(path, data);
			}
		}
		catch (const std::runtime_error&)
		{
			// A read-only cache or a full disk must not prevent joining with verified files.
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

	std::vector<utils::nt::handle<>> lock_packages(const std::vector<package_key>& packages, const std::atomic_bool& cancelled)
	{
		// A hash prefix selects one lock byte per cache. A mod and a map may select the same byte.
		std::map<std::pair<DWORD, fs::path>, const cache*> targets;
		for (const auto& [storage, hash] : packages)
		{
			const auto offset = std::stoul(std::string(hash.substr(0, 8)), nullptr, 16);
			targets.try_emplace({offset, storage->root}, storage);
		}

		std::vector<utils::nt::handle<>> locks;
		while (!cancelled)
		{
			for (const auto& [key, storage] : targets)
			{
				const auto handle = ReOpenFile(storage->lock, GENERIC_READ, FILE_SHARE_READ, 0);
				if (handle == INVALID_HANDLE_VALUE)
				{
					throw std::runtime_error("Could not open the download lock.");
				}

				utils::nt::handle<> file{handle};
				if (!LockFile(file, key.first, 0, 1, 0))
				{
					if (GetLastError() != ERROR_LOCK_VIOLATION)
					{
						throw std::runtime_error("Could not lock the downloaded package.");
					}

					break;
				}

				locks.push_back(std::move(file));
			}

			if (locks.size() == targets.size())
			{
				return locks;
			}

			// Never wait for another installer while holding part of the requested set.
			locks.clear();
			std::this_thread::sleep_for(50ms);
		}

		return {};
	}

	utils::nt::handle<> lock_package(const cache& storage, const std::string& hash, const std::atomic_bool& cancelled)
	{
		auto locks = lock_packages({{&storage, hash}}, cancelled);
		return locks.empty() ? utils::nt::handle<>{} : std::move(locks.front());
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
				if (parent.parent_path() == download.root && (path.filename() == "approved" || path.filename() == "manifest.json"))
				{
					remove_profile_hash_record(parent);
				}

				while (parent != download.root && fs::is_empty(parent))
				{
					fs::remove(parent);
					parent = parent.parent_path();
				}
			}
		}
	}
}
