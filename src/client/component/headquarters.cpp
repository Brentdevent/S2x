#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "fastfiles.hpp"
#include "headquarters.hpp"
#include "party.hpp"
#include "scheduler.hpp"
#include "scripting.hpp"

#include "console/console.hpp"

#include <utils/flags.hpp>
#include <utils/hook.hpp>

namespace headquarters
{
	namespace
	{
		static_assert(session_capacity == std::extent_v<decltype(game::PartyData::members)>);
		static_assert(session_capacity == std::extent_v<decltype(game::SessionData::members)>);

		constexpr auto startup_warning_delay = 120s;

		utils::hook::detour set_max_clients_hook;
		utils::hook::detour start_party_hook;

		enum class host_state
		{
			inactive,
			loading,
			ready,
			failed,
		};

		std::atomic<host_state> state{host_state::inactive};

		bool release_loading_screen()
		{
			// Clients unload this zone before joining HQ. The dedicated host has
			// no loading screen to dismiss.
			constexpr auto loading_zone = "mp_hub_allies_load";
			constexpr int loading_flags = 0x10;

			game::DB_SyncXAsset();
			const auto zones = fastfiles::get_loaded_zones();
			const auto loading = std::ranges::find_if(zones, [](const auto& zone)
			{
				return !_stricmp(zone.name.c_str(), loading_zone);
			});
			if (loading == zones.end())
			{
				return true;
			}

			// DB_LoadXAssets releases every zone with this flag.
			const auto shared = std::ranges::any_of(zones, [loading](const auto& zone)
			{
				return (zone.flags & loading_flags) && zone.index != loading->index;
			});
			if (loading->flags != loading_flags || shared)
			{
				return false;
			}

			game::XZoneInfo release{};
			release.freeFlags = loading_flags;
			game::DB_LoadXAssets(&release, 1, game::DB_LOAD_SYNC);
			return !fastfiles::is_zone_loaded(loading_zone);
		}

		game::PartyData* get_host_party(party::session::descriptor& descriptor)
		{
			if (!game::SV_Loaded() || party::loaded_map_name() != map_name || party::loaded_gametype() != gametype)
			{
				return nullptr;
			}

			auto* party_data = game::Lobby_GetPartyData(party_type);
			auto* session = game::Session_GetData(1);
			if (!party_data || !session || !session->sessionId || !game::Party_AreWeHost(party_data)
				|| !utils::hook::invoke<bool>(0x471200_g, party_data))
			{
				return nullptr;
			}

			descriptor = party::session::describe(*session);
			return party::session::valid_descriptor(descriptor) ? party_data : nullptr;
		}

		void wait_for_session()
		{
			// A restart during startup can reuse the pending check. It always
			// reads the current HQ session on the main thread.
			if (state.exchange(host_state::loading) == host_state::loading)
			{
				return;
			}

			const auto warn_at = std::chrono::steady_clock::now() + startup_warning_delay;
			scheduler::schedule([warn_at, warned = false]() mutable
			{
				party::session::descriptor descriptor{};
				if (get_host_party(descriptor))
				{
					if (!release_loading_screen())
					{
						state = host_state::failed;
						console::error("[HQ] Could not release the HQ loading screen.\n");
						return scheduler::cond_end;
					}

					state = host_state::ready;
					console::info("[HQ] Ready for players (%d slots).\n", player_capacity);
					return scheduler::cond_end;
				}

				if (!warned && std::chrono::steady_clock::now() >= warn_at)
				{
					console::warn("[HQ] Startup is taking longer than expected. Still waiting for the HQ session.\n");
					warned = true;
				}

				return scheduler::cond_continue;
			}, scheduler::pipeline::main, 100ms);
		}

		bool is_hq_party(game::PartyData* party_data)
		{
			// Session initialization (MP RVA 0x6FDEB0) maps hubSession to
			// Session_GetData(1) and Lobby_GetPartyData(2), not game party 0.
			return party_data && party_data == game::Lobby_GetPartyData(party_type);
		}

		void set_max_clients_stub(game::PartyData* party_data, const int value)
		{
			set_max_clients_hook.invoke<void>(party_data, is_hq_party(party_data) ? session_capacity : value);
		}

		char start_party_stub(game::PartyData* party_data, const unsigned int local_client,
			const unsigned int controller, const char flags, const int private_slots, int public_slots)
		{
			if (is_hq_party(party_data))
			{
				game::Party_SetMaxClients(party_data, session_capacity);
				public_slots = std::max(0, session_capacity - private_slots);
			}

			return start_party_hook.invoke<char>(party_data, local_client, controller,
				flags, private_slots, public_slots);
		}
	}

	bool is_host()
	{
		return game::environment::is_multiplayer() && game::environment::is_dedicated()
			&& utils::flags::has_flag("-hq");
	}

	void start()
	{
		if (!is_host() || state != host_state::inactive)
		{
			return;
		}

		console::info("[HQ] Starting...\n");

		// Stock handle_fullhub (persistentforeground.lua) uses this command.
		// SV_VirtualLobby_f -> 0x484130 switches out of the slim scene, stops
		// the old HQ, and requests the native full-HQ lifecycle. No game lobby
		// or map rotation is created. Keep its local owner in the native slot.
		game::Cbuf_AddText(0, "virtuallobby fullhub\n");

		wait_for_session();
	}

	bool get_connect_info(party::session::connect_info& info)
	{
		if (state != host_state::ready)
		{
			return false;
		}

		party::session::descriptor descriptor{};
		auto* party_data = get_host_party(descriptor);
		if (!party_data)
		{
			return false;
		}

		info = {};
		info.session = std::move(descriptor);
		info.map_name = map_name;
		info.gametype = gametype;
		info.max_players = player_capacity;
		info.match_running = true;

		for (auto member_index = 0; member_index < static_cast<int>(std::size(party_data->members)); ++member_index)
		{
			if (party_data->members[member_index].state >= 5
				&& !game::Party_IsMemberLocalPlayer(party_data, member_index)
				&& !game::Party_IsHost(party_data, member_index))
			{
				++info.player_count;
			}
		}

		return true;
	}

	class component final : public multiplayer_component
	{
	public:
		void post_unpack() override
		{
			if (!is_host())
			{
				return;
			}

			set_max_clients_hook.create(game::Party_SetMaxClients, set_max_clients_stub);
			start_party_hook.create(0x491DE0_g, start_party_stub);

			// A full map restart loads mp_hub_allies_load again. Fast restarts
			// keep the current assets and do not need another release.
			scripting::on_shutdown([](const int clear_scripts)
			{
				if (clear_scripts && state != host_state::inactive)
				{
					wait_for_session();
				}
			});
		}
	};
}

REGISTER_COMPONENT(headquarters::component)
