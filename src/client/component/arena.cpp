#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "game/game.hpp"
#include "game/content.hpp"
#include "game/content_manifest.hpp"

#include "arena.hpp"
#include "console/console.hpp"
#include "fastfiles.hpp"
#include "filesystem.hpp"

#include <utils/hook.hpp>
#include <utils/io.hpp>
#include <utils/nt.hpp>
#include <utils/string.hpp>

namespace arena
{
	namespace
	{
		std::recursive_mutex arena_mutex;
		std::vector<std::string> generated_maps;

		map_registration_scope* active_scope = nullptr;

		bool is_valid_map_name(const std::string& name)
		{
			return !name.empty() && std::ranges::all_of(name, [](const unsigned char character)
			{
				return std::isalnum(character) != 0 || character == '_';
			});
		}

		std::vector<std::filesystem::path> get_arena_roots()
		{
			auto roots = filesystem::get_search_paths();
			roots.emplace_back(utils::nt::library{}.get_folder());
			return roots;
		}

		void add_arena_file(const std::filesystem::path& path, std::vector<std::string>& map_names,
			std::string& arenas, const std::size_t capacity)
		{
			const auto map_name = utils::string::to_lower(utils::io::path_to_utf8(path.stem()));

			if (content::is_stock_map_zone(map_name) || std::ranges::find(map_names, map_name) != map_names.end())
			{
				return;
			}

			// Reserve the entry's leading newline and the native buffer's terminating NUL.
			const auto available = capacity > arenas.size() + 2 ? capacity - arenas.size() - 2 : 0;
			std::string data;
			if (!utils::io::read_file(path, &data, std::min(available, content::max_arena_size)))
			{
				std::error_code error;
				if (std::filesystem::file_size(path, error) > available && !error)
				{
					console::warn("[Arena] Not enough space in the arena buffer for '%s', skipping it\n", utils::io::path_to_utf8(path).data());
				}

				return;
			}

			if (data.empty())
			{
				return;
			}

			console::debug("[Arena] Adding '%s'\n", utils::io::path_to_utf8(path).data());

			map_names.emplace_back(map_name);
			arenas.append("\n");
			arenas.append(data);
		}

		void add_generated_arena(const std::string& map_name, std::vector<std::string>& map_names,
			std::string& arenas, const std::size_t capacity)
		{
			if (content::is_stock_map_zone(map_name) || std::ranges::find(map_names, map_name) != map_names.end())
			{
				return;
			}

			const std::string_view entry = utils::string::va("\n{\n\tmap \"%s\"\n\tlongname \"%s\"\n}\n",
				map_name.data(), map_name.data());
			if (arenas.size() + entry.size() >= capacity)
			{
				console::warn("[Arena] Not enough space in the arena buffer for '%s', skipping it\n", map_name.data());
				return;
			}

			map_names.emplace_back(map_name);
			arenas.append(entry);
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

		std::string get_custom_arenas(const std::size_t capacity)
		{
			std::lock_guard _(arena_mutex);

			std::vector<std::string> map_names;
			std::string arenas;
			const auto selected = fastfiles::get_session_usermap_arena();
			if (!selected.empty())
			{
				add_arena_file(selected, map_names, arenas, capacity);
				add_generated_arena(utils::io::path_to_utf8(selected.stem()), map_names, arenas, capacity);
			}

			for (const auto& root : get_arena_roots())
			{
				// zone/<map>.arena next to the map fastfile
				for_each_file(root / "zone", [&](const std::filesystem::directory_entry& entry)
				{
					std::error_code error;
					if (_wcsicmp(entry.path().extension().c_str(), L".arena") == 0 && entry.is_regular_file(error))
					{
						add_arena_file(entry.path(), map_names, arenas, capacity);
					}
				});

				// usermaps/<map>/<map>.arena, generated when only the fastfile is there
				for_each_file(root / "usermaps", [&](const std::filesystem::directory_entry& entry)
				{
					const auto map_name = utils::string::to_lower(utils::io::path_to_utf8(entry.path().filename()));
					std::error_code error;
					if (!is_valid_map_name(map_name) || content::is_stock_map_zone(map_name) || !entry.is_directory(error))
					{
						return;
					}

					const auto arena_path = entry.path() / (map_name + ".arena");
					if (utils::io::file_exists(arena_path.wstring()))
					{
						add_arena_file(arena_path, map_names, arenas, capacity);
					}
					else if (utils::io::file_exists((entry.path() / (map_name + ".ff")).wstring()))
					{
						add_generated_arena(map_name, map_names, arenas, capacity);
					}
				});
			}

			for (const auto& map_name : generated_maps)
			{
				add_generated_arena(map_name, map_names, arenas, capacity);
			}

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
	}

	namespace
	{
		void reparse_arenas()
		{
			mark_dirty();
			game::GameInfo_UpdateArenas();
		}
	}

	void mark_dirty()
	{
		// GameInfo_UpdateArenas only reparses the arena file when this flag is set (0x650A74).
		*game::mp::ui_arenas_dirty = 1;
	}

	map_registration_scope::map_registration_scope()
		: previous_(active_scope)
	{
		active_scope = this;
	}

	map_registration_scope::~map_registration_scope()
	{
		active_scope = this->previous_;

		if (this->keep_)
		{
			// An enclosing scope still decides whether the maps outlive it
			if (this->previous_)
			{
				this->previous_->maps_.insert(this->previous_->maps_.end(), this->maps_.begin(), this->maps_.end());
			}

			return;
		}

		if (this->maps_.empty())
		{
			return;
		}

		{
			std::lock_guard _(arena_mutex);
			for (const auto& name : this->maps_)
			{
				console::debug("[Arena] Removing unused map '%s' from the arena catalog\n", name.data());
				std::erase(generated_maps, name);
			}
		}

		reparse_arenas();
	}

	void map_registration_scope::keep()
	{
		this->keep_ = true;
	}

	bool register_map(const std::string& map_name)
	{
		const auto name = utils::string::to_lower(map_name);
		if (!game::environment::uses_multiplayer_binary() || !is_valid_map_name(name) || name.ends_with("_load")
			|| content::is_stock_map_zone(name) || !fastfiles::map_exists(name))
		{
			return false;
		}

		{
			std::lock_guard _(arena_mutex);
			if (std::ranges::find(generated_maps, name) == generated_maps.end())
			{
				generated_maps.emplace_back(name);

				if (active_scope)
				{
					active_scope->maps_.emplace_back(name);
				}
			}
		}

		console::info("[Arena] Adding map '%s' to the arena catalog\n", name.data());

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
