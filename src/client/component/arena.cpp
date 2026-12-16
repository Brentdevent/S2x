#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "game/game.hpp"
#include "game/content.hpp"
#include "game/content_manifest.hpp"

#include "arena.hpp"
#include "console/console.hpp"
#include "fastfiles.hpp"
#include "filesystem.hpp"

#include <utils/finally.hpp>
#include <utils/hook.hpp>
#include <utils/io.hpp>
#include <utils/nt.hpp>
#include <utils/string.hpp>

namespace arena
{
	namespace
	{
		std::recursive_mutex arena_mutex;
		std::string registered_map;

		bool is_valid_map_name(const std::string& name)
		{
			return !name.empty() && std::ranges::all_of(name, [](const unsigned char character)
			{
				return std::isalnum(character) != 0 || character == '_';
			});
		}

		bool has_usermap_arena(const std::filesystem::path& root, const std::filesystem::path& arena)
		{
			const auto name = utils::io::path_to_utf8(arena.stem());
			const auto directory = root / "usermaps" / arena.stem();
			return is_valid_map_name(name) && content::is_map_metadata_source(directory, name)
				&& utils::io::file_exists((directory / arena.filename()).wstring());
		}

		bool is_companion(const std::string_view name)
		{
			return name.ends_with("_load") || name.ends_with("_path") || name.ends_with("_preview");
		}

		// Parse one loose file in isolation. An incomplete block must never consume the
		// next map when UI_LoadArenas parses the concatenated buffer. LUI needs the
		// full strings that GameInfo_UpdateArenas truncates to 31 bytes (0x650B33).
		std::optional<custom_map> parse_map(const std::string& name, std::string& data)
		{
			if (data.empty() || data.find('\0') != std::string::npos)
			{
				return {};
			}

			game::Com_BeginParseSession(name.data());
			const auto end_parse = utils::finally([] { game::Com_EndParseSession(); });
			const char* cursor = data.data();
			const auto next = [&]() -> std::string
			{
				return cursor ? game::Com_Parse(&cursor) : "";
			};

			if (next() != "{")
			{
				return {};
			}

			custom_map map;
			std::unordered_set<std::string> keys;
			while (cursor)
			{
				const auto key = utils::string::to_lower(next());
				if (key == "}")
				{
					const auto* end = cursor;
					if (map.name != name || !next().empty() || cursor)
					{
						return {};
					}

					// Com_Parse treats an unterminated trailing block comment as EOF
					// (0x76AD71). Never let it swallow the following arena.
					if (end)
					{
						data.resize(static_cast<std::size_t>(end - data.data()));
					}

					map.longname = content::display_title(map.longname, name);
					return map;
				}

				const auto value = next();
				if (key.empty() || key == "{" || !keys.insert(key).second || value == "{" || value == "}")
				{
					return {};
				}

				if (key == "map")
				{
					map.name = utils::string::to_lower(value);
				}
				else if (key == "longname")
				{
					map.longname = value;
				}
				else if (key == "description")
				{
					map.description = value;
				}
				else if (key == "mapimage")
				{
					map.image = value;
				}
				else if (key == "gametype")
				{
					std::istringstream tokens(utils::string::to_lower(value));
					for (std::string token; tokens >> token;)
					{
						if (!map.gametypes.empty())
						{
							map.gametypes += ' ';
						}

						map.gametypes += token;
					}
				}
			}

			return {};
		}

		void for_each_file(const std::filesystem::path& directory,
			const std::function<void(const std::filesystem::directory_entry&)>& callback)
		{
			std::error_code error;
			for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error))
			{
				callback(*it);
			}
		}

		// Both consumers use the same search order. The native table also
		// accepts legacy zone files containing several maps.
		template <typename Callback>
		void for_each_arena(const bool include_usermaps, const Callback& visit)
		{
			std::unordered_set<std::string> seen;
			const auto add = [&](const std::filesystem::path& path, const bool usermap)
			{
				const auto name = utils::string::to_lower(utils::io::path_to_utf8(path.stem()));
				if (content::is_stock_map_zone(name) || is_companion(name) || seen.contains(name)
					|| (usermap && !content::is_map_metadata_source(path.parent_path(), name)))
				{
					return;
				}

				std::string data;
				if (utils::io::read_file(path, &data, content::max_arena_size) && !data.empty())
				{
					auto map = parse_map(name, data);
					if (map || !usermap)
					{
						visit(name, data, std::move(map));
						seen.emplace(name);
						return;
					}

					console::warn("[Arena] Ignoring malformed metadata for '%s'\n", name.data());
				}

				// A complete usermap owns its metadata even if missing or invalid.
				if (usermap)
				{
					seen.emplace(name);
				}
			};

			const auto selected = fastfiles::get_session_usermap_arena();
			if (include_usermaps && !selected.empty())
			{
				add(selected, true);
			}

			const auto install = utils::nt::library{}.get_folder();
			auto roots = filesystem::get_search_paths();
			roots.emplace_back(install);

			for (const auto& root : roots)
			{
				// zone/<map>.arena next to the map fastfile
				for_each_file(root / "zone", [&](const std::filesystem::directory_entry& entry)
				{
					std::error_code error;
					if (_wcsicmp(entry.path().extension().c_str(), L".arena") != 0 || !entry.is_regular_file(error))
					{
						return;
					}

					// Fastfiles prefer game/usermaps over game/zone. Mounted mods
					// keep their zone overrides, including metadata-only files.
					if (root == install && has_usermap_arena(root, entry.path()))
					{
						return;
					}

					add(entry.path(), false);
				});

				if (!include_usermaps)
				{
					continue;
				}

				for_each_file(root / "usermaps", [&](const std::filesystem::directory_entry& entry)
				{
					const auto name = utils::string::to_lower(utils::io::path_to_utf8(entry.path().filename()));
					std::error_code error;
					if (is_valid_map_name(name) && entry.is_directory(error))
					{
						add(entry.path() / (name + ".arena"), true);
					}
				});
			}
		}

		std::string native_arena(const std::string& name, const std::size_t capacity)
		{
			const auto directories = fastfiles::get_usermap_directories(name);
			if (directories.empty())
			{
				return {};
			}

			for (const auto& directory : directories)
			{
				if (!content::is_map_metadata_source(directory, name))
				{
					continue;
				}

				std::string data;
				if (utils::io::read_file(directory / (name + ".arena"), &data, content::max_arena_size)
					&& parse_map(name, data) && data.size() + 1 < capacity)
				{
					return "\n" + data;
				}

				if (directory.filename() == name)
				{
					break;
				}
			}

			// Console maps may have no metadata. Long descriptions can also
			// exceed the space remaining after the stock arenas.
			return utils::string::va("\n{\n\tmap \"%s\"\n\tlongname \"%s\"\n}\n", name.data(), name.data());
		}

		std::string get_custom_arenas(const std::size_t capacity)
		{
			std::lock_guard _(arena_mutex);
			std::string arenas;

			// UI_LoadArenas stops at 64 entries (0x650782). Only the active
			// usermap needs a native index. Never spend slots on browsing.
			if (!registered_map.empty())
			{
				arenas = native_arena(registered_map, capacity);
			}

			for_each_arena(false, [&](const std::string& name, const std::string& data, const auto& map)
			{
				if (!map && name != registered_map && arenas.size() + data.size() + 1 < capacity)
				{
					arenas += '\n';
					arenas += data;
				}
			});

			return arenas;
		}

		const char* read_arena_file_stub(const char* name, char* buffer, const int size)
		{
			auto* result = utils::hook::invoke<char*>(0xA7330_g, name, buffer, size); // DB_ReadRawFile
			if (!buffer || size <= 0)
			{
				return result;
			}

			if (!result)
			{
				buffer[0] = '\0';
			}

			const auto length = strnlen(buffer, static_cast<size_t>(size));
			const auto remaining = static_cast<size_t>(size) - length;
			const auto custom_arenas = get_custom_arenas(remaining);
			if (custom_arenas.empty() || custom_arenas.size() >= remaining)
			{
				return result;
			}

			std::memcpy(buffer + length, custom_arenas.data(), custom_arenas.size() + 1);
			return buffer;
		}

		void reparse_arenas()
		{
			mark_dirty();
			game::GameInfo_UpdateArenas();
		}
	}

	std::vector<custom_map> get_custom_maps()
	{
		std::vector<custom_map> maps;
		if (!game::mp::Sys_IsMainThread() || game::environment::is_dedicated())
		{
			return maps;
		}

		const auto& mode = game::environment::get_online_mode_info();
		for_each_arena(true, [&](const std::string& name, const std::string&, std::optional<custom_map> map)
		{
			if (map)
			{
				map->available = name.size() < 32 && content::valid_name(name) && !map->gametypes.empty()
					&& content::valid_map_for_mode(name, mode.token) && fastfiles::map_exists(name);
				maps.emplace_back(std::move(*map));
			}
		});

		std::ranges::sort(maps, {}, &custom_map::name);
		return maps;
	}

	void mark_dirty()
	{
		// GameInfo_UpdateArenas only reparses the arena file when this flag is set (0x650A74).
		*game::mp::ui_arenas_dirty = 1;
	}

	map_registration_scope::map_registration_scope()
	{
		std::lock_guard _(arena_mutex);
		previous_ = registered_map;
	}

	map_registration_scope::~map_registration_scope()
	{
		{
			std::lock_guard _(arena_mutex);
			if (keep_ || previous_ == registered_map)
			{
				return;
			}

			registered_map = std::move(previous_);
		}

		reparse_arenas();
	}

	void map_registration_scope::keep()
	{
		this->keep_ = true;
	}

	bool can_register_map(const std::string& name)
	{
		return game::environment::uses_multiplayer_binary() && name.size() < 32 && is_valid_map_name(name)
			&& !name.ends_with("_load") && !content::is_stock_map_zone(name) && fastfiles::map_exists(name);
	}

	bool register_map(const std::string& map_name)
	{
		const auto name = utils::string::to_lower(map_name);
		if (!can_register_map(name))
		{
			return false;
		}

		{
			std::lock_guard _(arena_mutex);
			registered_map = name;
		}

		console::info("[Arena] Registering map '%s' in the native arena table\n", name.data());
		reparse_arenas();
		return true;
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

			// UI_LoadArenas reading mp/basemaps.arena or mp/zmbasemaps.arena
			utils::hook::call(0x650762_g, read_arena_file_stub);
		}
	};
}

REGISTER_COMPONENT(arena::component)
