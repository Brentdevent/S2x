#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "console/console.hpp"
#include "download.hpp"
#include "fastfiles.hpp"
#include "filesystem.hpp"
#include "mods.hpp"
#include "scheduler.hpp"
#include "game/content.hpp"
#include "game/content_manifest.hpp"
#include "game/game.hpp"
#include "game/ui_scripting/execution.hpp"
#include "ui_scripting.hpp"
#include "images/overrides.hpp"

#include <utils/dds.hpp>
#include <chrono>
#include <memory>
#include <optional>

namespace map_preview
{
	namespace
	{
		constexpr auto browser_material = "map_preview_browser";
		constexpr auto lobby_material = "map_preview_lobby";

		struct request
		{
			std::string map;
			std::string material;
			std::optional<download::preview_source> session;
			std::optional<utils::dds::image> pixels;
			bool ready{};
		};

		struct previews
		{
			std::shared_ptr<request> browser;
			std::shared_ptr<request> lobby;
		};

		// Each LUI binding owns only the current request per surface. Queued
		// callbacks retain neither old DDS buffers nor native image pointers.
		bool upload(const std::weak_ptr<request>& pending, const std::chrono::steady_clock::time_point deadline)
		{
			auto current = pending.lock();
			if (!current)
			{
				return scheduler::cond_end;
			}

			try
			{
				// The lobby can ask before its UI zone has finished loading.
				if (!images::overrides::update_resident(current->material, *current->pixels))
				{
					if (std::chrono::steady_clock::now() < deadline)
					{
						return scheduler::cond_continue;
					}

					current->pixels.reset();
					return scheduler::cond_end;
				}
			}
			catch (const std::exception& error)
			{
				current->pixels.reset();
				console::warn("[Preview] Cannot upload %s: %s\n", current->map.data(), error.what());
				return scheduler::cond_end;
			}

			current->pixels.reset();
			current.reset(); // Only the LUI binding can keep this request alive.
			scheduler::once([pending]
			{
				const auto active = pending.lock();
				if (!active || !*game::hks::lui_lua_state || mods::is_changing())
				{
					return;
				}

				active->ready = true;
				if (active->session == download::get_session_preview(active->map))
				{
					ui_scripting::notify("map_preview_ready",
						{{"mapRef", active->map}, {"image", active->material}});
				}
			}, scheduler::main);
			return scheduler::cond_end;
		}

		void read_preview(const std::weak_ptr<request>& pending, const std::string& map,
			const std::vector<std::filesystem::path>& directories, const std::optional<download::preview_source>& session)
		{
			if (pending.expired())
			{
				return;
			}

			const auto path = session ? session->path : content::find_map_preview(map, directories);
			if (path.empty())
			{
				return;
			}

			try
			{
				content::file_stamp stamp;
				const auto stream = content::open_original(path, stamp);
				std::string hash;
				auto image = content::read_map_preview(stream.get(), stamp.size, session ? &hash : nullptr);

				// Another session can replace the optional file for the same gameplay package.
				if (session && hash != session->hash)
				{
					return;
				}

				if (const auto active = pending.lock())
				{
					active->pixels.emplace(std::move(image));
				}
				else
				{
					return;
				}

				const auto deadline = std::chrono::steady_clock::now() + 5s;
				scheduler::schedule([pending, deadline] { return upload(pending, deadline); }, scheduler::renderer, 25ms);
			}
			catch (const std::exception& e)
			{
				console::warn("[Preview] Ignoring %s_preview.dds: %s\n", map.data(), e.what());
			}
		}

		std::string get_preview(previews& slots, const std::string& name, const std::string& fallback,
			const bool browser)
		{
			const auto& mode = game::environment::get_online_mode_info();
			if (!game::mp::Sys_IsMainThread() || mods::is_changing() || name.size() >= 32 || !content::valid_name(name)
				|| !content::valid_map_for_mode(name, mode.token))
			{
				return {};
			}

			// The dedicated next-map panel also passes stock maps through this binding.
			if (content::is_stock_map_zone(name))
			{
				return fallback;
			}

			// Joining or leaving a server can change the active package without changing its map ID.
			const auto session = download::get_session_preview(name);
			auto& slot = browser ? slots.browser : slots.lobby;
			if (!slot || slot->map != name || slot->session != session)
			{
				slot = std::make_shared<request>();
				slot->map = name;
				slot->material = browser ? browser_material : lobby_material;
				slot->session = session;

				if (!session || !session->path.empty())
				{
					std::vector<std::filesystem::path> paths;
					if (!session)
					{
						paths = fastfiles::get_usermap_directories(name, filesystem::get_search_paths());
					}

					scheduler::once([pending = std::weak_ptr{slot}, name, paths = std::move(paths), session]
					{
						read_preview(pending, name, paths, session);
					}, scheduler::async);
				}
			}

			if (slot->ready)
			{
				return slot->material;
			}

			// A mounted mod may already supply a static mapimage.
			if (!fallback.empty() && !fallback.starts_with('$') && fallback.find('\0') == std::string::npos
				&& _stricmp(fallback.c_str(), browser_material) != 0 && _stricmp(fallback.c_str(), lobby_material) != 0
				&& game::DB_FindXAssetHeader(game::ASSET_TYPE_MATERIAL, fallback.data(), false).material
				&& !game::DB_IsXAssetDefault(game::ASSET_TYPE_MATERIAL, fallback.data()))
			{
				return fallback;
			}

			return {};
		}
	}

	class component final : public multiplayer_component
	{
	public:
		void post_unpack() override
		{
			if (game::environment::is_dedicated())
			{
				return;
			}

			ui_scripting::on_start([]
			{
				const auto lobby = ui_scripting::get_globals()["Lobby"].as<ui_scripting::table>();
				lobby["GetCustomMapPreview"] = [slots = std::make_shared<previews>()](
					const std::string& name, const std::string& fallback, const bool browser)
				{
					return get_preview(*slots, name, fallback, browser);
				};
			});
		}
	};
}

REGISTER_COMPONENT(map_preview::component)
