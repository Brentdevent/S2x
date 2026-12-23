#include <std_include.hpp>
#include "loader/component_loader.hpp"
#include "game/game.hpp"

#include "component/mods.hpp"
#include "script_extension.hpp"

#include <utils/finally.hpp>
#include <utils/io.hpp>
#include <utils/nt.hpp>

namespace gsc
{
	namespace
	{
		// Scr_AddString interns the whole string. Keep each result below the script allocator's 128 KiB limit.
		constexpr std::size_t max_file_size = 64 * 1024;
		constexpr std::size_t max_files = 1024;
		constexpr std::size_t max_path_size = 240;

		using file_handle = utils::nt::handle<INVALID_HANDLE_VALUE>;

		bool is_temporary_file(const std::filesystem::path& name)
		{
			// Also hide files left behind by an interrupted replacement.
			static const std::wregex pattern(LR"(\.s2x-[0-9]+-[0-9]+-[0-9]+\.tmp)", std::regex::icase);
			return name.native().starts_with(L'.') && std::regex_match(name.native(), pattern);
		}

		bool valid_name(const std::filesystem::path& name)
		{
			const auto& text = name.native();
			if (text.empty() || text.back() == L'.' || text.back() == L' ' ||
				text.find_first_of(L"/\\:<>\"|?*") != std::wstring::npos ||
				std::ranges::any_of(text, [](const wchar_t c) { return c < 32; }))
			{
				return false;
			}

			auto stem = text.substr(0, text.find(L'.'));
			while (stem.ends_with(L' '))
			{
				stem.pop_back();
			}

			for (const auto* device : {L"con", L"prn", L"aux", L"nul", L"conin$", L"conout$"})
			{
				if (_wcsicmp(stem.c_str(), device) == 0)
				{
					return false;
				}
			}

			// Windows also accepts superscript 1, 2 and 3 in COM and LPT device names.
			constexpr std::wstring_view digits = L"0123456789\u00B9\u00B2\u00B3";
			return stem.size() != 4 || digits.find(stem[3]) == std::wstring_view::npos ||
				(_wcsnicmp(stem.c_str(), L"com", 3) != 0 && _wcsnicmp(stem.c_str(), L"lpt", 3) != 0);
		}

		std::filesystem::path script_path(const std::string_view input)
		{
			if (input.empty() || input.size() > max_path_size)
			{
				return {};
			}

			wchar_t buffer[max_path_size]{};
			const auto length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(),
				static_cast<int>(input.size()), buffer, static_cast<int>(std::size(buffer)));
			if (!length)
			{
				return {};
			}

			// Check the original components before normalization can remove "..".
			const std::filesystem::path path{buffer, buffer + length};
			if (path.has_root_path())
			{
				return {};
			}

			for (const auto& part : path)
			{
				if (!part.empty() && part != L"." && !valid_name(part))
				{
					return {};
				}
			}

			return path.lexically_normal();
		}

		struct script_directory
		{
			std::filesystem::path path = utils::io::extended_path(utils::nt::library{}.get_path().parent_path());
			std::vector<file_handle> parents;

			bool enter(const std::filesystem::path& name, const bool create)
			{
				path /= name;
				if (create && !CreateDirectoryW(path.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
				{
					return false;
				}

				// A rename needs write sharing on the directory. Deny delete sharing to keep each parent pinned.
				file_handle handle = CreateFileW(path.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE,
					nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
				BY_HANDLE_FILE_INFORMATION info{};
				if (!handle || !GetFileInformationByHandle(handle, &info) ||
					(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != FILE_ATTRIBUTE_DIRECTORY)
				{
					return false;
				}

				parents.push_back(std::move(handle));
				return true;
			}

			bool open(const std::filesystem::path& directory, const bool create)
			{
				const auto mod = mods::get_loaded_mod();
				if (!enter(L"s2x", create) || !enter(L"scriptdata", create) ||
					!enter(mod.empty() ? L"base" : L"mods", create))
				{
					return false;
				}

				if (!mod.empty())
				{
					const std::filesystem::path name{std::u8string(mod.begin(), mod.end())};
					if (!valid_name(name) || !enter(name, create))
					{
						return false;
					}
				}

				for (const auto& part : directory)
				{
					if (!part.empty() && part != L"." && !enter(part, create))
					{
						return false;
					}
				}

				return true;
			}
		};

		struct script_file
		{
			script_directory directory;
			std::filesystem::path path;
			file_handle handle;
			std::uint64_t size{};

			bool open(const std::filesystem::path& relative, const DWORD access = GENERIC_READ,
				const DWORD share_mode = FILE_SHARE_READ)
			{
				const auto write = (access & GENERIC_WRITE) != 0;
				const auto name = relative.filename();
				if (name.empty() || name == L"." || is_temporary_file(name) || !directory.open(relative.parent_path(), write))
				{
					return false;
				}

				path = directory.path / name;
				handle = CreateFileW(path.c_str(), access, share_mode, nullptr, OPEN_EXISTING,
					FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
				if (!handle)
				{
					// Only a genuinely missing file can be created by the subsequent rename.
					return write && GetLastError() == ERROR_FILE_NOT_FOUND;
				}

				BY_HANDLE_FILE_INFORMATION info{};
				if (!GetFileInformationByHandle(handle, &info) || info.nNumberOfLinks != 1 ||
					(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
				{
					return false;
				}

				size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
				return true;
			}

			bool read_text(std::string& data, const std::size_t limit = max_file_size) const
			{
				if (size > limit)
				{
					return false;
				}

				data.resize(size);
				DWORD read{};
				return ReadFile(handle, data.data(), static_cast<DWORD>(size), &read, nullptr) &&
					read == size && data.find('\0') == std::string::npos;
			}
		};

		std::string read_file(const std::filesystem::path& path)
		{
			script_file file;
			std::string data;
			if (!file.open(path) || !file.read_text(data))
			{
				return {};
			}

			return data;
		}

		std::optional<int> query_file_size(const std::filesystem::path& path)
		{
			// Metadata queries can share the file with a writer that allows readers.
			script_file file;
			if (!file.open(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE))
			{
				return std::nullopt;
			}

			// Clamp large files to the largest signed GSC integer.
			return static_cast<int>(std::min<std::uint64_t>(file.size, std::numeric_limits<int>::max()));
		}

		bool mark_for_deletion(const HANDLE handle)
		{
			FILE_DISPOSITION_INFO discard{true};
			return SetFileInformationByHandle(handle, FileDispositionInfo, &discard, sizeof(discard)) != 0;
		}

		bool remove_file(const std::filesystem::path& path)
		{
			script_file file;
			return file.open(path, DELETE | FILE_READ_ATTRIBUTES) && mark_for_deletion(file.handle);
		}

		bool write_text(const HANDLE handle, const std::string_view data)
		{
			DWORD written{};
			return WriteFile(handle, data.data(), static_cast<DWORD>(data.size()), &written, nullptr) && written == data.size();
		}

		bool replace_file(script_file& file, const std::string_view data)
		{
			// Keep the temporary file exclusively open until the rename.
			const auto temporary = file.directory.path / std::format(L".s2x-{}-{}-{}.tmp",
				GetCurrentProcessId(), GetCurrentThreadId(), GetTickCount64());
			const file_handle output = CreateFileW(temporary.c_str(), GENERIC_WRITE | DELETE, 0,
				nullptr, CREATE_NEW, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
			if (!output)
			{
				return false;
			}

			auto cleanup = utils::finally([&] { mark_for_deletion(output); });

			if (!write_text(output, data) || !FlushFileBuffers(output))
			{
				return false;
			}

			// Only replace an existing file if we opened and validated it above.
			const auto mode = file.handle ? utils::nt::rename_mode::replace : utils::nt::rename_mode::no_replace;
			file.handle.reset();
			if (!utils::nt::rename_file(output, file.path, mode))
			{
				return false;
			}

			cleanup.cancel();
			return true;
		}

		bool write_file(const std::filesystem::path& path, const std::string_view data, const bool append)
		{
			script_file file;
			const auto access = append ? GENERIC_READ | GENERIC_WRITE : GENERIC_WRITE;
			if (data.size() > max_file_size || !file.open(path, access))
			{
				return false;
			}

			if (!append || !file.handle)
			{
				return replace_file(file, data);
			}

			// Reading the entire file validates the existing text and leaves the same handle at EOF.
			std::string existing;
			return file.read_text(existing, max_file_size - data.size()) && write_text(file.handle, data);
		}

		std::vector<std::string> list_files(const std::filesystem::path& path)
		{
			script_directory directory;
			if (path.empty() || !directory.open(path, false))
			{
				return {};
			}

			std::vector<std::string> files;
			std::error_code error;
			for (std::filesystem::directory_iterator it(directory.path, error), end; it != end; it.increment(error))
			{
				const auto name = it->path().filename();
				if (!valid_name(name) || is_temporary_file(name) ||
					!std::filesystem::is_regular_file(it->symlink_status(error)) ||
					std::filesystem::hard_link_count(it->path(), error) != 1)
				{
					continue;
				}

				auto relative = utils::io::path_to_utf8(path == L"." ? name : path / name);
				if (relative.size() <= max_path_size)
				{
					files.push_back(std::move(relative));
				}

				if (files.size() == max_files)
				{
					break;
				}
			}

			std::ranges::sort(files);
			return files;
		}

		std::filesystem::path path_argument(const bool write = false)
		{
			const auto count = game::Scr_GetNumParam();
			const auto valid_args = write
				? (count == 2 || count == 3) && game::Scr_GetType(1) == game::VAR_STRING &&
					(count == 2 || game::Scr_GetType(2) == game::VAR_INTEGER)
				: count == 1;
			if (!valid_args || game::Scr_GetType(0) != game::VAR_STRING)
			{
				scr_error(write ? "writefile expects a path, text and optional append flag" : "expected one path string");
				return {};
			}

			return script_path(game::Scr_GetString(0));
		}

		void scr_write_file()
		{
			const auto path = path_argument(true);
			const auto* data = game::Scr_GetString(1);
			const auto append = game::Scr_GetNumParam() == 3 && game::Scr_GetInt(2) != 0;
			game::Scr_AddInt(write_file(path, data, append));
		}

		void scr_list_files()
		{
			const auto files = list_files(path_argument());
			game::Scr_MakeArray();
			for (const auto& file : files)
			{
				game::Scr_AddString(file.c_str());
				game::Scr_AddArray();
			}
		}
	}

	class script_io final : public multiplayer_component
	{
	public:
		void post_unpack() override
		{
			add_function("readfile", []
			{
				game::Scr_AddString(read_file(path_argument()).c_str());
			});

			add_function("writefile", scr_write_file);

			add_function("fileexists", []
			{
				game::Scr_AddInt(query_file_size(path_argument()).has_value());
			});

			add_function("filesize", []
			{
				game::Scr_AddInt(query_file_size(path_argument()).value_or(0));
			});

			add_function("removefile", []
			{
				game::Scr_AddInt(remove_file(path_argument()));
			});

			add_function("createdirectory", []
			{
				const auto path = path_argument();
				game::Scr_AddInt(!path.empty() && script_directory{}.open(path, true));
			});

			add_function("directoryexists", []
			{
				const auto path = path_argument();
				game::Scr_AddInt(!path.empty() && script_directory{}.open(path, false));
			});

			add_function("listfiles", scr_list_files);
		}
	};
}

REGISTER_COMPONENT(gsc::script_io)
