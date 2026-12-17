#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "game/content.hpp"
#include "game/content_manifest.hpp"
#include "game/game.hpp"

#include "fastfiles.hpp"
#include "gsc/script_extension.hpp"

#include <utils/hook.hpp>
#include <utils/string.hpp>

namespace map_cinematic
{
	namespace
	{
		constexpr std::size_t movie_path_size = 256;

		std::filesystem::path find_usermap_movie(const std::string_view map)
		{
			const auto name = utils::string::to_lower(std::string{map});
			if (!content::valid_name(name) || content::is_stock_map_zone(name)
				|| !content::valid_map_for_mode(name, game::environment::get_online_mode_info().token))
			{
				return {};
			}

			try
			{
				return content::find_map_cinematic(name, fastfiles::get_usermap_directories(name));
			}
			catch (const std::runtime_error&)
			{
				return {};
			}
		}

		std::string playback_path(const std::string_view map)
		{
			const auto path = find_usermap_movie(map);
			if (path.empty())
			{
				return {};
			}

			try
			{
				// GetFileAttributesA and BinkOpen need the same untruncated ANSI path.
				auto value = path.string();
				if (value.size() < movie_path_size && std::filesystem::path(value) == path)
				{
					return value;
				}
			}
			catch (const std::runtime_error&)
			{
				// The package can still be played with the static loading screen.
			}

			return {};
		}

		bool resolve_movie_path(char* buffer, const int size, const int folder, const char* name, const char* extension)
		{
			// These are the first video path probes, before the stock localized
			// and default folders. Keep the logical movie name and flags intact.
			constexpr std::string_view prefix = "mp\\";
			constexpr std::string_view suffix = "_load";
			const std::string_view movie = name ? name : "";
			if (movie.starts_with(prefix) && movie.ends_with(suffix))
			{
				const auto path = playback_path(movie.substr(prefix.size(), movie.size() - prefix.size() - suffix.size()));
				if (!path.empty() && size > 0 && path.size() < static_cast<std::size_t>(size))
				{
					std::memcpy(buffer, path.c_str(), path.size() + 1);
					return true;
				}
			}

			return utils::hook::invoke<bool>(0x765E10_g, buffer, size, folder, name, extension);
		}

		char start_or_defer_loading_movie(const char* map)
		{
			// SV_SpawnServer skips CL_MapLoading when the frontend state is 1
			// (0x6DC55C). The preloaded lobby path at 0x6DC548 is untouched.
			if (*game::frontend_state == 1 || playback_path(map).empty())
			{
				return utils::hook::invoke<char>(0x83550_g, map);
			}

			return 0;
		}

		void map_loading(const char* map, const char* gametype)
		{
			// CL_MapLoading calls CL_Disconnect (0x81191), which stops the
			// queued movie at 0x6DD7A before the renderer can open it.
			utils::hook::invoke<void>(0x80DF0_g, map, gametype);

			if (!playback_path(map).empty())
			{
				// The stock helper owns migration checks, dvar 1135 and playback.
				utils::hook::invoke<char>(0x83550_g, map);
			}
		}
	}

	class component final : public multiplayer_component
	{
	public:
		void post_unpack() override
		{
			// The host can serve a movie even when its own path is too long
			// or cannot be represented in the local code page for playback.
			gsc::add_function("hasusermaploadingcinematic", []
			{
				const auto* map = game::Dvar_FindMalleableVar("mapname");
				game::Scr_AddInt(game::environment::is_zombies() && map && map->current.string
					&& !find_usermap_movie(map->current.string).empty());
			});

			if (game::environment::is_dedicated())
			{
				return;
			}

			// CL_PreloadMap and SV_SpawnServer share the existence check and
			// the Bink open path. Audio sidecars and menu movies stay native.
			utils::hook::call(0x86ED51_g, resolve_movie_path);
			utils::hook::call(0x86E236_g, resolve_movie_path);
			utils::hook::call(0x6DC523_g, start_or_defer_loading_movie);
			utils::hook::call(0x6DC5B4_g, map_loading);
		}
	};
}

REGISTER_COMPONENT(map_cinematic::component)
