#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "game/game.hpp"
#include "game/content.hpp"
#include "game/content_manifest.hpp"

#include "arena.hpp"
#include "command.hpp"
#include "console/console.hpp"
#include "fastfiles.hpp"
#include "filesystem.hpp"
#include "mods.hpp"
#include "scheduler.hpp"

#include <utils/concurrency.hpp>
#include <utils/hook.hpp>
#include <utils/io.hpp>
#include <utils/nt.hpp>
#include <utils/string.hpp>

namespace fastfiles
{
	namespace
	{
		// DB_FindXAssetEntry (0xA0FC0) reduces the name hash modulo this
		constexpr auto db_hash_table_size = 0x48800u;

		// Zone slots in g_zones (0x58360E0, stride 0x5B0)
		constexpr auto max_zone_slots = 0x421u;

		constexpr auto ui_zone_alloc_flags = 4;

		constexpr auto mod_zone_alloc_flags = 0x10000000;
		constexpr auto mod_zone_name = "mod";

		constexpr auto physpreset_size = 0x88u;
		constexpr auto xanim_size = 0xC0u;
		constexpr auto techset_size = 0x3A0u;
		constexpr auto loaded_sound_size = 0x58u;
		constexpr auto weapon_complete_def_size = 0x1090u;

		std::vector<std::string> user_zones;

		template <game::XAssetType Type, size_t ElementSize, size_t Size>
		void reallocate_asset_pool()
		{
			alignas(16) static std::uint8_t pool[sizeof(void*) + ElementSize * Size]{};

			utils::hook::set<void*>(&game::mp::g_assetPool[Type], pool);
			game::mp::g_poolSize[Type] = static_cast<int>(Size);
		}

		void reallocate_asset_pools()
		{
			reallocate_asset_pool<game::ASSET_TYPE_PHYSPRESET, physpreset_size, 128 * 4>();
			reallocate_asset_pool<game::ASSET_TYPE_XANIM, xanim_size, 12000 * 2>();
			reallocate_asset_pool<game::ASSET_TYPE_TECHSET, techset_size, 3584 * 2>();
			reallocate_asset_pool<game::ASSET_TYPE_LOADED_SOUND, loaded_sound_size, 12000 * 2>();
			reallocate_asset_pool<game::ASSET_TYPE_RAWFILE, sizeof(game::RawFile), 1536 * 2>();
			reallocate_asset_pool<game::ASSET_TYPE_STRINGTABLE, sizeof(game::StringTable), 400 * 2>();
		}

		// makeshift database read (0xA0B00)
		class db_read_lock
		{
		public:
			db_read_lock()
			{
				InterlockedIncrement(game::mp::db_assetReadCount);
				while (*game::mp::db_assetWriteCount)
				{
					Sleep(0);
				}
			}

			~db_read_lock()
			{
				InterlockedDecrement(game::mp::db_assetReadCount);
			}

			db_read_lock(const db_read_lock&) = delete;
			db_read_lock& operator=(const db_read_lock&) = delete;
		};

		utils::hook::detour sys_create_file_hook;
		utils::hook::detour db_fastfile_exists_hook;

		HANDLE open_zone_file(const std::filesystem::path& path)
		{
			return CreateFileW(path.wstring().data(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
				FILE_FLAG_OVERLAPPED, nullptr);
		}

		struct session_usermap
		{
			std::string name;
			std::filesystem::path directory;

			bool operator==(const session_usermap&) const = default;
		};

		utils::concurrency::container<session_usermap> session_map;
		utils::concurrency::container<std::string> loading_map;
		utils::concurrency::container<std::unordered_set<std::string>> custom_zones;

		HANDLE try_open_zone_file(const std::filesystem::path& path, const bool log_open)
		{
			std::error_code error;
			if (!std::filesystem::is_regular_file(path, error) || error)
			{
				return INVALID_HANDLE_VALUE;
			}

			const auto handle = open_zone_file(path);
			if (handle != INVALID_HANDLE_VALUE && log_open)
			{
				console::debug("[Fastfiles] Opening '%s'\n", utils::io::path_to_utf8(path).data());
			}

			return handle;
		}

		// Sys_CreateFile (0x770450) prefixes the file with a 0x100 byte folder string from the table at
		// 0xD8896C0. Folder 0 holds zones and folder 1 localized zones. The native strings depend on the
		// install (0x78B240): "zone\\" and "zone\\<language>\\" when the game folder has a zone directory,
		// otherwise "" and "<language>\\". Custom zones always use the zone/ layout, so only the language
		// directory is taken from the native table.
		constexpr auto zone_folder = 0;
		constexpr auto localized_zone_folder = 1;
		constexpr auto folder_name_size = 0x100u;

		int get_zone_folder(const std::string& zone)
		{
			// DB_LoadZone uses DB_IsLocalizedZone to choose the folder for the fastfile.
			return utils::hook::invoke<int>(0xA3BE0_g, zone.data()) ? localized_zone_folder : zone_folder;
		}

		std::string get_zone_folder_name(const int folder)
		{
			const auto* name = reinterpret_cast<const char*>(0xD8896C0_g + folder_name_size * folder);
			return {name, strnlen(name, folder_name_size)};
		}

		std::string get_language_folder()
		{
			auto language = get_zone_folder_name(localized_zone_folder);
			if (language.starts_with("zone\\") || language.starts_with("zone/"))
			{
				language.erase(0, 5);
			}

			while (!language.empty() && (language.back() == '\\' || language.back() == '/'))
			{
				language.pop_back();
			}

			if (language.empty() || std::strpbrk(language.data(), "/\\:") || language.find("..") != std::string::npos)
			{
				return {};
			}

			return language;
		}

		std::vector<std::filesystem::path> get_custom_directories(const std::vector<std::filesystem::path>& roots,
			const std::filesystem::path& zone, const std::span<const std::string_view> names)
		{
			std::vector<std::filesystem::path> maps;
			for (auto name = names.begin(); name != names.end(); ++name)
			{
				if (!name->empty() && std::find(names.begin(), name, *name) == name)
				{
					maps.emplace_back(std::filesystem::path{"usermaps"} / *name);
				}
			}

			std::vector<std::filesystem::path> directories;
			for (const auto& root : roots)
			{
				if (!zone.empty())
				{
					directories.push_back(root / zone);
				}

				for (const auto& map : maps)
				{
					directories.push_back(root / map);
				}
			}

			const auto game_directory = utils::nt::library{}.get_folder();
			for (const auto& map : maps)
			{
				directories.push_back(game_directory / map);
			}

			return directories;
		}

		// An empty optional delegates to the stock loader.
		std::optional<HANDLE> find_custom_file(const int folder, const char* filename, const bool exact_map = false)
		{
			if (!filename || !*filename || std::strpbrk(filename, "/\\:"))
			{
				return std::nullopt;
			}

			const auto name = utils::string::to_lower(filename);
			const auto stem = std::string_view{name}.substr(0, name.rfind('.'));
			const auto names = content::map_zone_names(stem);
			auto candidates = std::span{names}.first(exact_map ? 1 : names.size());
			if (name.ends_with(".ff") || name.ends_with(".pak") || name.ends_with(".arena"))
			{
				// Retail maps and their optional zones always use the engine's own files.
				if (content::is_stock_map_zone(stem))
				{
					return std::nullopt;
				}

				const auto selected = session_map.copy();
				if (!selected.name.empty() && std::ranges::find(candidates, selected.name) != candidates.end())
				{
					return try_open_zone_file(content::map_file_path(selected.directory, name), !exact_map);
				}

				// A loose map and another map's companion can have the same filename.
				if (!exact_map && names.front() != names.back())
				{
					const auto owner = loading_map.copy();
					const auto match = std::ranges::find(candidates, owner);
					if (!owner.empty() && match != candidates.end())
					{
						candidates = {match, 1};
					}
				}
			}

			std::filesystem::path zone_directory = "zone";
			if (folder == localized_zone_folder)
			{
				const auto language = get_language_folder();
				if (language.empty())
				{
					zone_directory.clear();
				}
				else
				{
					zone_directory /= language;
				}
			}

			for (const auto& path : get_custom_directories(filesystem::get_search_paths(), zone_directory, candidates))
			{
				const auto handle = try_open_zone_file(path / filename, !exact_map);
				if (handle != INVALID_HANDLE_VALUE)
				{
					return handle;
				}
			}

			return std::nullopt;
		}

		HANDLE sys_create_file_stub(const int folder, const char* filename)
		{
			const auto file = folder == zone_folder || folder == localized_zone_folder
				? find_custom_file(folder, filename) : std::nullopt;
			if (!file)
			{
				return sys_create_file_hook.invoke<HANDLE>(folder, filename);
			}

			if (*file != INVALID_HANDLE_VALUE && !game::environment::is_dedicated())
			{
				const auto name = utils::string::to_lower(filename);
				if (name.ends_with(".ff"))
				{
					custom_zones.access([&](auto& zones) { zones.insert(name.substr(0, name.size() - 3)); });
				}
			}

			return *file;
		}

		bool zone_exists(const std::string& zone, const bool exact_map)
		{
			if (!game::environment::uses_multiplayer_binary())
			{
				return false;
			}

			const auto folder = get_zone_folder(zone);
			const auto filename = zone + ".ff";
			const auto custom = find_custom_file(folder, filename.c_str(), exact_map);
			const auto handle = custom ? *custom : sys_create_file_hook.invoke<HANDLE>(folder, filename.c_str());
			if (handle == INVALID_HANDLE_VALUE)
			{
				return false;
			}

			CloseHandle(handle);
			return true;
		}

		bool db_fastfile_exists_stub(const char* name, const int file_type)
		{
			// SV_StartMap checks the stock .ff path separately from the zone loader.
			if (file_type == 0 && name && *name)
			{
				if (const auto file = find_custom_file(get_zone_folder(name), utils::string::va("%s.ff", name)))
				{
					if (*file == INVALID_HANDLE_VALUE)
					{
						return false;
					}

					CloseHandle(*file);
					return true;
				}
			}

			return db_fastfile_exists_hook.invoke<bool>(name, file_type);
		}

		bool is_ui_zone(const char* name)
		{
			return name && (!_stricmp(name, "ui_mp") || !_stricmp(name, "ui_zm_mp"));
		}

		bool is_mod_zone_loaded()
		{
			return std::ranges::any_of(get_loaded_zones(), is_mod_zone);
		}

		// DB_LoadXAssets (0xA4F60) unloads the assets of every zone matching the free flags, but only
		// releases zone memory and g_zoneHandles slots through DB_UnloadXAssetsMemoryForZone (0xADCE0)
		// for the stock flags 0x100, 0x20, 8, 0x10, 4, 2 and 0x200. Release the mod zone explicitly.
		void free_mod_zone()
		{
			if (!is_mod_zone_loaded())
			{
				return;
			}

			game::XZoneInfo info{};
			info.freeFlags = mod_zone_alloc_flags;
			game::DB_LoadXAssets(&info, 1, game::DB_LOAD_ASYNC);

			utils::hook::invoke<void>(0xADCE0_g, mod_zone_alloc_flags, mod_zone_alloc_flags);
		}

		void append_mod_zones(std::vector<game::XZoneInfo>& zones)
		{
			const auto has_mod = !mods::get_loaded_mod().empty();
			if (!is_multiplayer_client() && !has_mod && user_zones.empty())
			{
				return;
			}

			// The engine owns zones it queues itself and resident zones this batch won't free.
			std::unordered_set<std::string> names;
			int free_flags = 0;
			for (const auto& zone : zones)
			{
				free_flags |= zone.freeFlags;
				if (zone.name)
				{
					names.emplace(utils::string::to_lower(zone.name));
				}
			}

			for (const auto& zone : get_loaded_zones())
			{
				if (!(zone.flags & free_flags))
				{
					names.emplace(utils::string::to_lower(zone.name));
				}
			}

			const auto append = [&](const char* name)
			{
				if (names.emplace(name).second && exists(name))
				{
					zones.push_back({name, mod_zone_alloc_flags, 0});
					console::info("[Fastfiles] Loading zone '%s'\n", name);
				}
			};

			// Two blank 2D materials, shared by every map. Dedicated servers
			// never need UI textures or the optional local preview files.
			if (is_multiplayer_client())
			{
				append("map_previews");
			}

			if (has_mod)
			{
				append(mod_zone_name);
			}

			for (const auto& name : user_zones)
			{
				append(name.data());
			}
		}

		bool should_add_mod_zones(const std::vector<game::XZoneInfo>& zones)
		{
			const auto has_ui_zone = std::ranges::any_of(zones, [](const game::XZoneInfo& zone)
			{
				return is_ui_zone(zone.name);
			});

			return has_ui_zone && !is_mod_zone_loaded();
		}

		bool skip_localized_zone = false;

		void update_skip_localized_zone(const char* name)
		{
			skip_localized_zone = false;
			if (!name || !*name)
			{
				return;
			}

			const auto* language = utils::hook::invoke<const char*>(0x72D2F0_g); // SEH_GetCurrentLanguageName
			const std::string localized_name = utils::string::va("%s_%s", language, name);
			if (exists(localized_name))
			{
				return;
			}

			console::debug("[Fastfiles] Zone '%s' has no '%s', not loading localized zones for it\n", name,
				localized_name.data());
			skip_localized_zone = true;
		}

		game::mp::XZone* get_zone(const unsigned int index)
		{
			if (index >= max_zone_slots)
			{
				return nullptr;
			}

			return reinterpret_cast<game::mp::XZone*>(&game::g_zones[sizeof(game::mp::XZone) * index]);
		}

		void print_pool_usages()
		{
			int counts[game::ASSET_TYPE_COUNT]{};
			get_asset_counts(counts);

			auto total = 0;
			for (auto i = 0; i < game::ASSET_TYPE_COUNT; i++)
			{
				const auto type = static_cast<game::XAssetType>(i);
				const auto limit = get_pool_size(type);
				if (counts[i] == 0 && limit == 0)
				{
					continue;
				}

				total += counts[i];
				console::info("%-32s %6i / %i\n", game::DB_GetXAssetTypeName(type), counts[i], limit);
			}

			console::info("%i assets loaded\n", total);
		}
	}

	bool is_multiplayer_client()
	{
		return game::environment::uses_multiplayer_binary() && !game::environment::is_dedicated();
	}

	void load_zones_with_optional_mod(game::XZoneInfo* zones, const unsigned int count, const game::DBSyncMode sync_mode)
	{
		std::vector<game::XZoneInfo> data(zones, zones + count);

		// The mod zone shares the lifetime of the ui zones
		const auto frees_ui_zones = std::ranges::any_of(data, [](const game::XZoneInfo& zone)
		{
			return (zone.freeFlags & ui_zone_alloc_flags) != 0;
		});

		if (frees_ui_zones)
		{
			free_mod_zone();
		}

		if (should_add_mod_zones(data))
		{
			append_mod_zones(data);
		}

		game::DB_LoadXAssets(data.data(), static_cast<unsigned int>(data.size()), sync_mode);
	}

	bool exists(const std::string& zone)
	{
		return zone_exists(zone, false);
	}

	bool map_exists(const std::string& map)
	{
		return zone_exists(map, true);
	}

	void set_loading_map(const std::string_view map)
	{
		// The DB thread can open companion files after the main thread starts the map.
		loading_map.access([&](std::string& name) { name = utils::string::to_lower(std::string{map}); });
	}

	void set_session_usermap(const std::string& map, const std::filesystem::path& map_root,
		const std::filesystem::path& mod_root)
	{
		session_usermap next;
		if (content::valid_name(map) && !content::is_stock_map_zone(map))
		{
			if (!map_root.empty())
			{
				next = {map, map_root / "usermaps" / map};
			}
			else if (!mod_root.empty())
			{
				std::error_code error;
				const auto zone = mod_root / "zone";
				if (std::filesystem::is_regular_file(zone / (map + ".ff"), error))
				{
					next = {map, zone};
				}
			}
		}

		session_map.access([&](session_usermap& selection)
		{
			if (selection != next)
			{
				selection = std::move(next);
				arena::mark_dirty();
			}
		});
	}

	std::filesystem::path get_session_usermap_arena()
	{
		const auto map = session_map.copy();
		return map.name.empty() ? std::filesystem::path{} : map.directory / (map.name + ".arena");
	}

	std::vector<std::filesystem::path> get_usermap_directories(const std::string& map)
	{
		const auto name = utils::string::to_lower(map);
		if (!content::valid_name(name) || content::is_stock_map_zone(name) || !map_exists(name))
		{
			return {};
		}

		const auto selected = session_map.copy();
		if (!selected.directory.empty() && selected.name == name)
		{
			return {selected.directory};
		}

		return get_usermap_directories(name, filesystem::get_search_paths());
	}

	std::vector<std::filesystem::path> get_usermap_directories(const std::string& map,
		const std::vector<std::filesystem::path>& roots)
	{
		auto directories = get_custom_directories(roots, "zone", std::array{std::string_view{map}});

		// Sys_CreateFile falls back to the install's zone folder after the custom search paths.
		const auto install = game::environment::get_binary_path(game::environment::get_mode()).parent_path();
		directories.push_back(install / get_zone_folder_name(zone_folder));
		return directories;
	}

	bool is_zone_loaded(const std::string& zone)
	{
		return std::ranges::any_of(get_loaded_zones(), [&](const zone_info& info)
		{
			return !_stricmp(info.name.data(), zone.data());
		});
	}

	bool try_load_zone(const std::string& zone, const int alloc_flags)
	{
		if (zone.empty() || !exists(zone))
		{
			return false;
		}

		game::XZoneInfo info{};
		info.name = zone.data();
		info.allocFlags = alloc_flags;
		info.freeFlags = 0;

		game::DB_LoadXAssets(&info, 1, game::DB_LOAD_ASYNC_WAIT_ALLOC);
		return true;
	}

	bool is_mod_zone(const zone_info& info)
	{
		return (info.flags & mod_zone_alloc_flags) != 0;
	}

	std::string get_zone_name(const unsigned int index)
	{
		const auto* zone = get_zone(index);
		if (!zone)
		{
			return {};
		}

		return std::string(zone->name, strnlen(zone->name, sizeof(zone->name)));
	}

	bool is_stock_lua_file(const game::LuaFile& file)
	{
		if (!file.name)
		{
			return false;
		}

		db_read_lock lock;
		const auto* entry = game::mp::DB_FindXAssetEntry(game::ASSET_TYPE_LUAFILE, file.name);
		if (!entry || entry->asset.header.luaFile != &file)
		{
			return false;
		}

		const auto zone = utils::string::to_lower(get_zone_name(entry->zoneIndex));
		// A mod can also supply a fastfile with the name of a shared UI zone.
		if (zone.empty() || zone == mod_zone_name ||
			custom_zones.access<bool>([&](const auto& zones) { return zones.contains(zone); }))
		{
			return false;
		}

		// Downloadable map zones are named for their mp_ map, including localized and cache variants.
		const auto names = content::map_zone_names(zone);
		return std::ranges::none_of(names, [](const auto name) { return name.starts_with("mp_"); })
			|| content::is_stock_map_zone(zone);
	}

	void forget_custom_zones(const std::vector<std::string>& names)
	{
		custom_zones.access([&](auto& zones)
		{
			for (const auto& name : names)
			{
				zones.erase(utils::string::to_lower(name));
			}
		});
	}

	std::vector<zone_info> get_loaded_zones()
	{
		std::vector<zone_info> result;

		const auto count = std::min(static_cast<unsigned int>(std::max(*game::mp::g_zoneCount, 0)), max_zone_slots);
		result.reserve(count);

		for (auto i = 0u; i < count; i++)
		{
			const auto index = game::mp::g_zoneHandles[i];
			const auto* zone = get_zone(index);
			if (!zone)
			{
				continue;
			}

			result.emplace_back(index, get_zone_name(index), zone->flags);
		}

		return result;
	}

	void enum_asset_entries(const game::XAssetType type, const std::function<void(game::XAssetEntry*)>& callback,
		const bool include_override)
	{
		db_read_lock lock;

		for (auto bucket = 0u; bucket < db_hash_table_size; bucket++)
		{
			for (auto i = game::mp::db_hashTable[bucket]; i;)
			{
				auto* entry = &game::mp::g_assetEntryPool[i];

				if (entry->asset.type == type)
				{
					callback(entry);

					if (include_override)
					{
						for (auto next = entry->nextOverride; next;)
						{
							auto* override_entry = &game::mp::g_assetEntryPool[next];
							callback(override_entry);
							next = override_entry->nextOverride;
						}
					}
				}

				i = entry->nextHash;
			}
		}
	}

	void get_asset_counts(int (&counts)[game::ASSET_TYPE_COUNT])
	{
		std::memset(counts, 0, sizeof(counts));

		db_read_lock lock;

		for (auto bucket = 0u; bucket < db_hash_table_size; bucket++)
		{
			for (auto i = game::mp::db_hashTable[bucket]; i;)
			{
				const auto* entry = &game::mp::g_assetEntryPool[i];

				for (const auto* current = entry; current;)
				{
					const auto type = static_cast<int>(current->asset.type);
					if (type >= 0 && type < game::ASSET_TYPE_COUNT)
					{
						counts[type]++;
					}

					current = current->nextOverride ? &game::mp::g_assetEntryPool[current->nextOverride] : nullptr;
				}

				i = entry->nextHash;
			}
		}
	}

	void reallocate_weapon_pool()
	{
		reallocate_asset_pool<game::ASSET_TYPE_WEAPON, weapon_complete_def_size, 826 * 2>();
	}

	int get_pool_size(const game::XAssetType type)
	{
		if (type < 0 || type >= game::ASSET_TYPE_COUNT)
		{
			return 0;
		}

		return game::mp::g_poolSize[type];
	}

	void reload_mod_zone(const std::function<void()>& on_loaded)
	{
		if (!game::environment::uses_multiplayer_binary())
		{
			on_loaded();
			return;
		}

		scheduler::once([on_loaded]
		{
			free_mod_zone();

			std::vector<game::XZoneInfo> zones;
			append_mod_zones(zones);
			if (!zones.empty())
			{
				// DB_LOAD_SYNC waits in DB_LoadXAssets until the zone is loaded, so the mod's assets
				// are available before the caller continues (e.g. restarting LUI)
				game::DB_LoadXAssets(zones.data(), static_cast<unsigned int>(zones.size()), game::DB_LOAD_SYNC);
			}

			on_loaded();
		}, scheduler::pipeline::main);
	}

	class component final : public generic_component
	{
	public:
		void post_unpack() override
		{
			if (!game::environment::uses_multiplayer_binary())
			{
				return;
			}

			reallocate_asset_pools();

			sys_create_file_hook.create(game::mp::Sys_CreateFile, sys_create_file_stub);
			db_fastfile_exists_hook.create(game::DB_FastfileExists, db_fastfile_exists_stub);

			// allow unsigned ff
			utils::hook::set<std::uint8_t>(0x4A6BC3_g, 0xEB);

			// ui group free and reload, and the post gfx group load, all call DB_LoadXAssets
			utils::hook::call(0x8DF12_g, load_zones_with_optional_mod);
			utils::hook::call(0x8DFCD_g, load_zones_with_optional_mod);
			utils::hook::call(0x89B38B_g, load_zones_with_optional_mod);

			// skip localized zones if map is zone is custom
			const auto skip_localized_stub = utils::hook::assemble([](utils::hook::assembler& a)
			{
				const auto skip = a.new_label();

				a.test(r13d, r13d);
				a.jnz(skip);

				a.pushad64();
				a.mov(rcx, rbp);
				a.call_aligned(update_skip_localized_zone);
				a.popad64();

				a.push(rax);
				a.mov(rax, &skip_localized_zone);
				a.cmp(byte_ptr(rax), 0);
				a.pop(rax);
				a.jnz(skip);

				a.jmp(0xA5A24_g);

				a.bind(skip);
				a.jmp(0xA5AC2_g);
			});

			utils::hook::nop(0xA5A1B_g, 9);
			utils::hook::jump(0xA5A1B_g, skip_localized_stub);

			command::add("loadzone", [](const command::params& params)
			{
				if (params.size() < 2)
				{
					console::info("usage: loadzone <zone> [allocFlags]\n");
					return;
				}

				const auto name = utils::string::to_lower(params.get(1));
				const auto keeps_zone = params.size() < 3;
				const auto alloc_flags = keeps_zone
					? mod_zone_alloc_flags
					: static_cast<int>(std::strtol(params.get(2), nullptr, 0));

				// A pending load can register a localized companion before the requested zone.
				game::DB_SyncXAsset();
				if (is_zone_loaded(name))
				{
					console::info("loadzone: zone '%s' is already loaded\n", name.data());
					return;
				}

				if (!try_load_zone(name, alloc_flags))
				{
					console::warn("loadzone: zone '%s' could not be found\n", name.data());
					return;
				}

				if (keeps_zone && std::ranges::find(user_zones, name) == user_zones.end())
				{
					user_zones.emplace_back(name);
				}

				console::info("Loading zone '%s' (flags 0x%X)\n", name.data(), alloc_flags);
			});

			command::add("poolUsages", []
			{
				print_pool_usages();
			});

			command::add("listZones", []
			{
				const auto zones = get_loaded_zones();
				for (const auto& zone : zones)
				{
					console::info("[%3u] %-48s flags 0x%X\n", zone.index, zone.name.data(), zone.flags);
				}

				console::info("%zu zones loaded\n", zones.size());
			});
		}
	};
}

REGISTER_COMPONENT(fastfiles::component)
