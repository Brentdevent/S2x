#include <std_include.hpp>
#include "player_profile.hpp"
#include "game.hpp"
#include "component/console/console.hpp"

#include <utils/finally.hpp>
#include <utils/flags.hpp>
#include <utils/io.hpp>
#include <utils/nt.hpp>
#include <utils/string.hpp>

namespace player_profile
{
	namespace
	{
		namespace fs = std::filesystem;

		fs::path profiles_directory()
		{
			return utils::io::extended_path(game::get_appdata_path() / "profiles");
		}

		std::string normalize_name(const std::string& name)
		{
			const auto result = utils::string::to_lower(name);
			const auto alphanumeric = [](const char c)
			{
				return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
			};
			if (result.empty() || result.size() > 32 || !alphanumeric(result.front())
				|| !std::all_of(result.begin(), result.end(), [&](const char c)
				{
					return alphanumeric(c) || c == '_' || c == '-';
				}))
			{
				throw std::runtime_error("Use 1-32 letters, numbers, underscores or hyphens; start with a letter or number.");
			}

			if (result == "con" || result == "prn" || result == "aux" || result == "nul"
				|| (result.size() == 4 && (result.starts_with("com") || result.starts_with("lpt"))
					&& result.back() >= '1' && result.back() <= '9'))
			{
				throw std::runtime_error("That profile name is reserved by Windows.");
			}

			return result;
		}

		fs::path legacy_directory_for(const std::string& name)
		{
			return name == "default" ? fs::path{"players2/user"} : fs::path{"players2/profiles"} / name / "user";
		}

		fs::path directory_for(const std::string& name)
		{
			return game::environment::is_dedicated() ? legacy_directory_for(name) : profiles_directory() / name;
		}

		std::string read_selection(const fs::path& file)
		{
			std::string saved;
			if (!utils::io::read_file(file, &saved, 32))
			{
				throw std::runtime_error("Unable to read the selected player profile.");
			}

			return saved.empty() ? "default" : normalize_name(saved);
		}

		// Readers must only see a complete save, including when restoring one from an old installation.
		template <typename Writer>
		bool publish_file(const fs::path& file, const bool replace, const Writer& write)
		{
			std::error_code error;
			fs::create_directories(file.parent_path(), error);
			if (error)
			{
				return false;
			}

			auto temporary = file;
			temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetCurrentThreadId()) + L".tmp";
			const auto cleanup = utils::finally([&]
			{
				std::error_code ignored;
				fs::remove(temporary, ignored);
			});

			if (!write(temporary))
			{
				return false;
			}

			const auto flags = MOVEFILE_WRITE_THROUGH | (replace ? MOVEFILE_REPLACE_EXISTING : 0);
			if (MoveFileExW(temporary.c_str(), file.c_str(), flags))
			{
				return true;
			}

			const auto reason = GetLastError();
			return !replace && (reason == ERROR_FILE_EXISTS || reason == ERROR_ALREADY_EXISTS)
				&& fs::is_regular_file(file, error);
		}

		bool write_file(const fs::path& file, const std::string& data, const bool replace)
		{
			return publish_file(file, replace, [&](const fs::path& temporary)
			{
				std::ofstream stream{temporary, std::ios::binary | std::ios::trunc};
				stream.write(data.data(), static_cast<std::streamsize>(data.size()));
				stream.close();
				return stream.good();
			});
		}

		std::optional<std::string> load_selection()
		{
			if (game::environment::is_dedicated())
			{
				return "default";
			}

			if (utils::flags::has_flag("-profile"))
			{
				const auto value = utils::flags::get_value("-profile");
				if (!value)
				{
					throw std::runtime_error("Usage: s2x.exe -profile <name>");
				}

				return normalize_name(*value);
			}

			try
			{
				const auto file = profiles_directory() / "profile.txt";
				if (!fs::exists(file))
				{
					const fs::path legacy{"players2/profile.txt"};
					if (!fs::exists(legacy))
					{
						return "default";
					}

					if (!write_file(file, read_selection(legacy), false))
					{
						return std::nullopt;
					}
				}

				return read_selection(file);
			}
			catch (const std::runtime_error&)
			{
				// An unreadable or invalid saved preference needs an explicit choice.
				return std::nullopt;
			}
		}

		struct profile
		{
			std::optional<std::string> name{load_selection()};
			fs::path directory{name ? directory_for(*name) : fs::path{}};
			utils::nt::handle<> reservation;
		};

		profile& selected()
		{
			static profile value;
			return value;
		}

		utils::nt::handle<> acquire_profile_reservation(const std::string& profile_name)
		{
			const auto mutex_name = profile_name == "default" ? "s2x_mutex" : "s2x_profile_" + profile_name;
			const auto deadline = std::chrono::steady_clock::now() + 5s;

			for (;;)
			{
				const auto mutex = CreateMutexA(nullptr, FALSE, mutex_name.c_str());
				const auto error = GetLastError();
				if (!mutex)
				{
					throw std::runtime_error("Unable to reserve the S2x player profile.");
				}

				if (error != ERROR_ALREADY_EXISTS)
				{
					return {mutex};
				}

				// Our handle would keep the previous game's reservation alive while we wait.
				CloseHandle(mutex);

				const auto now = std::chrono::steady_clock::now();
				if (now >= deadline)
				{
					throw std::runtime_error("Profile '" + profile_name
						+ "' is still in use. Close the other S2x instance and try again, or choose another profile.");
				}

				std::this_thread::sleep_until(std::min(deadline, now + 100ms));
			}
		}

		void copy_writable_file(const fs::path& source, const fs::path& destination)
		{
			fs::copy_file(source, destination, fs::copy_options::overwrite_existing);
			fs::permissions(destination, fs::perms::owner_write, fs::perm_options::add);
		}

		fs::path design_marker(const fs::path& file)
		{
			return file.parent_path() / L".legacy-imported" / file.stem();
		}

		void record_design_slot(const fs::path& marker)
		{
			if (!fs::is_regular_file(marker) && !write_file(marker, {}, false))
			{
				throw fs::filesystem_error("Unable to record the player design slot", marker,
					std::make_error_code(std::errc::io_error));
			}
		}

		void import_design(const fs::path& source, const fs::path& destination)
		{
			const auto marker = design_marker(destination);
			if (fs::is_regular_file(marker))
			{
				return;
			}

			if (!fs::is_regular_file(destination) && !publish_file(destination, false, [&](const fs::path& temporary)
			{
				copy_writable_file(source, temporary);
				return true;
			}))
			{
				throw fs::filesystem_error("Unable to import a player design", source, destination,
					std::make_error_code(std::errc::io_error));
			}

			record_design_slot(marker);
		}

		template <typename Visit>
		void visit_design_entries(const fs::path& directory, const Visit& visit)
		{
			std::error_code error;
			fs::directory_iterator it(directory, error);
			const fs::directory_iterator end;
			for (; !error && it != end; it.increment(error))
			{
				try
				{
					visit(*it);
				}
				catch (const fs::filesystem_error& failure)
				{
					console::warn("[Profile] Skipping this design import for now: %s\n", failure.what());
				}
			}

			if (error && error != std::errc::no_such_file_or_directory)
			{
				console::warn("[Profile] Unable to scan %s: %s\n",
					utils::io::path_to_utf8(directory).c_str(), error.message().c_str());
			}
		}

		void import_legacy_designs(const fs::path& legacy, const fs::path& destination)
		{
			for (const auto* category : {L"emblems", L"paintjobs"})
			{
				visit_design_entries(legacy / category, [&](const fs::directory_entry& owner)
				{
					if (!fs::is_directory(owner.symlink_status()))
					{
						return;
					}

					const auto target = destination / category / owner.path().filename();
					visit_design_entries(owner.path(), [&](const fs::directory_entry& slot)
					{
						if (_wcsicmp(slot.path().extension().c_str(), L".ugc") == 0
							&& fs::is_regular_file(slot.symlink_status()))
						{
							import_design(slot.path(), target / slot.path().filename());
						}
					});
				});
			}
		}

		bool is_progress_entry(const fs::directory_entry& entry)
		{
			const auto file = entry.path().filename();
			if (file.native().front() == L'.' || _wcsicmp(file.extension().c_str(), L".tmp") == 0
				|| _wcsicmp(file.c_str(), L"desktop.ini") == 0 || _wcsicmp(file.c_str(), L"thumbs.db") == 0
				|| _wcsicmp(file.c_str(), L"emblems") == 0 || _wcsicmp(file.c_str(), L"paintjobs") == 0)
			{
				return false;
			}

			// bdStorage accepts arbitrary flat filenames. Keep unknown stat groups with the rest of the save.
			return _wcsicmp(file.c_str(), L"marketplace.json") == 0
				|| _wcsicmp(file.c_str(), L"achievements.json") == 0 || entry.is_regular_file();
		}

		bool has_saved_progress(const fs::path& directory)
		{
			if (!fs::exists(directory))
			{
				return false;
			}

			for (const auto& entry : fs::directory_iterator(directory))
			{
				if (is_progress_entry(entry))
				{
					return true;
				}
			}

			return false;
		}

		void finish_progress_import(const fs::path& pending, const fs::path& destination)
		{
			for (const auto& entry : fs::directory_iterator(pending))
			{
				const auto target = destination / entry.path().filename();
				if (MoveFileExW(entry.path().c_str(), target.c_str(), MOVEFILE_WRITE_THROUGH))
				{
					continue;
				}

				const auto error = GetLastError();
				if ((error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) && fs::is_regular_file(target))
				{
					// Keep any local file restored or saved since the snapshot was taken.
					fs::remove(entry.path());
					continue;
				}

				throw fs::filesystem_error("Unable to publish the player save", entry.path(), target,
					std::error_code(static_cast<int>(error), std::system_category()));
			}
		}

		void prepare_directory(const fs::path& legacy, const fs::path& destination)
		{
			// This directory holds a complete snapshot before any files are published. Empty means complete.
			const auto pending = destination / L".legacy-progress";
			if (fs::is_directory(pending))
			{
				finish_progress_import(pending, destination);
				return;
			}

			if (has_saved_progress(destination) || !has_saved_progress(legacy))
			{
				fs::create_directories(destination);
				return;
			}

			fs::create_directories(destination.parent_path());
			auto staging = destination;
			staging += ".import";
			while (!fs::create_directory(staging))
			{
				staging += "_";
			}

			auto cleanup = utils::finally([&]
			{
				std::error_code ignored;
				fs::remove_all(staging, ignored);
			});

			for (const auto& entry : fs::directory_iterator(legacy))
			{
				const auto file = entry.path().filename();
				if (!is_progress_entry(entry))
				{
					continue;
				}

				if (!entry.is_regular_file())
				{
					throw fs::filesystem_error("Expected a regular profile save file", entry.path(),
						std::make_error_code(std::errc::invalid_argument));
				}

				copy_writable_file(entry.path(), staging / file);
			}

			fs::create_directories(destination);
			if (MoveFileExW(staging.c_str(), pending.c_str(), MOVEFILE_WRITE_THROUGH))
			{
				cleanup.cancel();
			}
			else
			{
				const auto error = GetLastError();
				if (!fs::is_directory(pending))
				{
					throw fs::filesystem_error("Unable to import the player profile", legacy, pending,
						std::error_code(static_cast<int>(error), std::system_category()));
				}
			}

			finish_progress_import(pending, destination);
		}

		void check_selection_allowed()
		{
			if (utils::flags::has_flag("-profile"))
			{
				throw std::runtime_error("Remove -profile from the command line to select a profile in the launcher.");
			}

			if (selected().reservation)
			{
				throw std::runtime_error("Restart S2x to switch profiles.");
			}
		}

		fs::path user_file_path(const std::string& name)
		{
			// Demonware stat groups use flat filenames within the selected profile.
			if (name.empty() || name.back() == '.' || name.back() == ' ' || name.find('\0') != std::string::npos
				|| name.find_first_of("/\\:*?\"<>|") != std::string::npos)
			{
				return {};
			}

			fs::path filename;
			try
			{
				filename = utils::io::path_from_utf8(name);
			}
			catch (const fs::filesystem_error&)
			{
				return {};
			}

			return utils::io::extended_path(user_directory() / filename);
		}
	}

	const std::optional<std::string>& selected_name()
	{
		return selected().name;
	}

	const std::string& name()
	{
		const auto& current = selected_name();
		if (!current)
		{
			throw std::runtime_error("Couldn't load the saved profile choice. "
				"Choose a profile in the launcher or use -profile <name>.");
		}

		return *current;
	}

	const std::filesystem::path& user_directory()
	{
		reserve();
		return selected().directory;
	}

	bool read_user_file(const std::string& name, std::string* data)
	{
		const auto file = user_file_path(name);
		return !file.empty() && utils::io::read_file(file, data);
	}

	bool write_user_file(const std::string& name, const std::string& data)
	{
		const auto file = user_file_path(name);
		return !file.empty() && write_file(file, data, true);
	}

	bool can_upload_design(const fs::path& relative)
	{
		if (game::environment::is_dedicated())
		{
			return true;
		}

		try
		{
			const auto file = user_directory() / relative;
			if (!fs::is_regular_file(file) && !fs::is_regular_file(design_marker(file)))
			{
				const auto source = utils::io::extended_path(legacy_directory_for(name()) / relative);
				// A design pending the next import must not be allocated as a new, empty slot.
				return !fs::is_directory(fs::symlink_status(source.parent_path()))
					|| !fs::is_regular_file(fs::symlink_status(source));
			}
			return true;
		}
		catch (const fs::filesystem_error& failure)
		{
			console::warn("[Profile] Unable to check the design slot for upload: %s\n", failure.what());
			return false;
		}
	}

	void delete_design_file(const fs::path& relative)
	{
		const auto file = utils::io::extended_path(user_directory() / relative);
		if (!game::environment::is_dedicated() && fs::is_regular_file(file))
		{
			// Record this occupied AppData slot before removing it, including designs created locally.
			record_design_slot(design_marker(file));
		}
		fs::remove(file);
	}

	void reserve()
	{
		auto& value = selected();
		if (game::environment::is_dedicated() || value.reservation)
		{
			return;
		}

		const auto& profile_name = name();
		auto reservation = acquire_profile_reservation(profile_name);

		const auto legacy = utils::io::extended_path(legacy_directory_for(profile_name));
		prepare_directory(legacy, value.directory);
		import_legacy_designs(legacy, value.directory);
		value.reservation = std::move(reservation);
	}

	std::vector<std::string> list()
	{
		std::vector<std::string> result{"default"};
		for (const auto& root : {profiles_directory(), fs::path{"players2/profiles"}})
		{
			// Keep the profiles already found if another folder is unreadable.
			std::error_code scan_error;
			for (fs::directory_iterator it(root, scan_error), end; !scan_error && it != end; it.increment(scan_error))
			{
				std::error_code entry_error;
				if (!it->is_directory(entry_error))
				{
					continue;
				}

				try
				{
					result.push_back(normalize_name(utils::io::path_to_utf8(it->path().filename())));
				}
				catch (const std::runtime_error&)
				{
					// Ignore directories that are not valid profile names.
				}
			}
		}

		if (const auto& current = selected_name())
		{
			result.push_back(*current);
		}

		std::sort(result.begin() + 1, result.end());
		result.erase(std::remove(result.begin() + 1, result.end(), "default"), result.end());
		result.erase(std::unique(result.begin(), result.end()), result.end());
		return result;
	}

	bool select(const std::string& name)
	{
		check_selection_allowed();
		const auto normalized = normalize_name(name);
		const auto directory = directory_for(normalized);
		if (normalized != "default" && !fs::is_directory(directory) && !fs::is_directory(legacy_directory_for(normalized)))
		{
			throw std::runtime_error("That profile does not exist. Create it first.");
		}

		selected().name = normalized;
		selected().directory = directory;
		return write_file(profiles_directory() / "profile.txt", normalized, true);
	}

	bool create(const std::string& name)
	{
		check_selection_allowed();
		const auto normalized = normalize_name(name);
		const auto directory = directory_for(normalized);
		if (normalized != "default" && !fs::exists(legacy_directory_for(normalized).parent_path()))
		{
			// Report a parent-folder failure against its own path in the launcher.
			fs::create_directories(directory.parent_path());
			if (fs::create_directory(directory))
			{
				return select(normalized);
			}
		}

		throw std::runtime_error("That profile already exists. Select it from the list.");
	}

	std::string relaunch_arguments()
	{
		// Pin the selection across updater/mode relaunches even if another launcher
		// changes the saved choice. Explicit command-line arguments are already retained.
		return game::environment::is_dedicated() || utils::flags::has_flag("-profile")
			? std::string{} : "-profile " + name();
	}
}
