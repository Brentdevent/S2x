#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "party.hpp"
#include "arena.hpp"
#include "custom_match.hpp"
#include "dedicated_party.hpp"
#include "party_client.hpp"
#include "fastfiles.hpp"
#include "download.hpp"
#include "content_server.hpp"
#include "mods.hpp"
#include "headquarters.hpp"
#include "command.hpp"
#include "scheduler.hpp"
#include "network.hpp"
#include "voice.hpp"

#include "game/dvars.hpp"
#include "game/packet_routing.hpp"
#include "game/content.hpp"
#include "game/party_invite.hpp"
#include "game/ui_scripting/execution.hpp"

#include "ui_scripting.hpp"

#include "console/console.hpp"

#include <utils/hook.hpp>
#include <utils/finally.hpp>
#include <utils/download.hpp>
#include <utils/string.hpp>
#include <utils/cryptography.hpp>
#include <utils/info_string.hpp>

namespace party
{
	int get_connected_client_count();

	namespace
	{
		utils::hook::detour cl_connect_hook;
		utils::hook::detour disconnect_command_hook;
		const game::dvar_t* change_team_enabled{};
		bool client_map_session_active{};

		bool party_join_is_blocked_by_zombies_wave_stub(const void*, const int)
		{
			return false;
		}

		bool can_change_assigned_team()
		{
			return (game::environment::is_dedicated() || client_map_session_active)
				&& change_team_enabled && change_team_enabled->current.enabled;
		}

		bool has_assigned_team_stub(const char client_num)
		{
			const auto has_assigned_team = game::mp::SV_HasAssignedTeam_Internal(client_num);
			return has_assigned_team && !can_change_assigned_team();
		}

		std::uint64_t update_session_team_stub(const char client_num)
		{
			// Preserve the stock propagation from gclient::sessionTeam into the
			// server character info before publishing the new PartyMember team.
			const auto team = utils::hook::invoke<std::uint64_t>(0x547A60_g, client_num);

			if (can_change_assigned_team()
				&& game::mp::SV_HasAssignedTeam_Internal(client_num))
			{
				game::mp::SV_SetAssignedTeam(client_num, static_cast<int>(team));
			}

			return team;
		}

		struct connect_state_t
		{
			game::netadr_s host{};
			std::string challenge{};
			std::string expected_session_id{};
			std::string rotation_session_id{};
			session::kind rotation_kind{session::kind::none};
			join_admission admission{};
			bool follow_party{};
			bool reconnecting{};
			bool host_defined{ false };
			bool query_pending{};
			std::uint64_t attempt_id{};
		};

		connect_state_t connect_state{};
		constexpr auto deferred_download_url = "@query";
		std::optional<utils::info_string> pending_download_info;
		std::weak_ptr<const std::uint64_t> queued_connection;

		struct reconnect_session_t
		{
			std::string session_id;
			join_admission admission{};
		};

		// Reconnect reuses the last target's invitation after its query state has been cleared.
		reconnect_session_t reconnect_session{};

		struct queued_map_start_t
		{
			std::string map_name{};
			std::string gametype{};
			bool set_gametype{};
		};

		std::optional<queued_map_start_t> queued_map_start{};

		enum class listen_map_transition_phase
		{
			none,
			waiting_for_frontend,
			starting,
		};

		listen_map_transition_phase listen_map_phase{ listen_map_transition_phase::none };
		constexpr auto listen_map_transition_timeout = 90s;

		bool parse_info_int(const std::string& value, const int minimum,
			const int maximum, int& result)
		{
			if (value.empty())
			{
				return false;
			}

			int parsed{};
			const auto [end, error] = std::from_chars(
				value.data(), value.data() + value.size(), parsed);
			if (error != std::errc{} || end != value.data() + value.size()
				|| parsed < minimum || parsed > maximum)
			{
				return false;
			}

			result = parsed;
			return true;
		}

		bool is_matching_ip_endpoint(const game::netadr_s& lhs, const game::netadr_s& rhs)
		{
			const auto lhs_is_ip = lhs.type == game::NA_IP || lhs.type == game::NA_BROADCAST;
			const auto rhs_is_ip = rhs.type == game::NA_IP || rhs.type == game::NA_BROADCAST;
			return lhs_is_ip && rhs_is_ip && lhs.addr == rhs.addr && lhs.port == rhs.port;
		}

		void clear_pending_connect_query()
		{
			pending_download_info.reset();
			connect_state.query_pending = false;
			connect_state.challenge.clear();
			connect_state.expected_session_id.clear();
			connect_state.rotation_session_id.clear();
			connect_state.rotation_kind = session::kind::none;
			connect_state.admission = {};
			connect_state.follow_party = false;
			connect_state.reconnecting = false;
		}

		std::uint64_t invalidate_connection_attempt()
		{
			voice::reset_session_state();
			++connect_state.attempt_id;
			queued_connection.reset();
			download::cancel();

			// A new connection supersedes pending map changes, including queued UI starts.
			listen_map_phase = listen_map_transition_phase::none;
			queued_map_start.reset();

			clear_pending_connect_query();
			party_client::cancel_pending_connection();
			return connect_state.attempt_id;
		}

		bool get_map_index(const std::string& map_name, int& map_index)
		{
			const auto& mode = game::environment::get_online_mode_info();
			if (!content::valid_map_for_mode(map_name, mode.token))
			{
				console::error(
					"Map '%s' is not a %s map.\n",
					map_name.data(), mode.token.data());
				return false;
			}

			if (game::environment::is_zombies())
			{
				if (!fastfiles::map_exists(map_name))
				{
					console::error(
						"Zombies map '%s' is not installed locally "
						"(checked the zone, usermaps and mod folders).\n",
						map_name.data());
					return false;
				}

				// The sorted UI lookup is deliberately disabled by stock Zombies.
				// Refresh the mode-selected arena catalog and use its authoritative
				// unsorted map-name lookup instead.
				game::GameInfo_UpdateArenas();
				arena::map_registration_scope registration;
				map_index = game::GameInfo_GetIndexForMapName(map_name.data());
				if (map_index < 0 && arena::register_map(map_name))
				{
					map_index = game::GameInfo_GetIndexForMapName(map_name.data());
				}

				if (map_index < 0)
				{
					console::error(
						"Zombies map '%s' is not present in the stock arena catalog.\n",
						map_name.data());
					return false;
				}

				registration.keep();
				return true;
			}

			// The sorted UI lookup returns zero for both a missing map and its first
			// entry. Validate membership with the unambiguous catalog lookup first.
			game::GameInfo_UpdateArenas();
			arena::map_registration_scope registration;
			if (game::GameInfo_GetIndexForMapName(map_name.data()) < 0
				&& (!arena::register_map(map_name) || game::GameInfo_GetIndexForMapName(map_name.data()) < 0))
			{
				console::error(
					"Multiplayer map '%s' is not present in the stock arena catalog.\n",
					map_name.data());
				return false;
			}

			registration.keep();
			map_index = game::UI_GetListIndexFromMapName(map_name.data());
			return true;
		}

		void set_max_agents(const uint8_t amount)
		{
			// Part of handleGo sets max_agents in the party data.
			const auto lobby_ref = game::Lobby_GetLocalClientData(0);
			if (!lobby_ref)
			{
				return;
			}

			const auto settings_index = game::Lobby_GetGameSettingsIndex(lobby_ref);
			const auto settings = utils::hook::invoke<std::uintptr_t>(0x924650_g, settings_index);

			if (!settings)
			{
				return;
			}

			*reinterpret_cast<std::uint8_t*>(settings + 0x31) = amount;
		}

		void set_party_map_settings(const std::string& map_name, const std::string& gametype)
		{
			// Both MP and Zombies launch through the native selected party.
			game::UI_SetMap(map_name.data(), gametype.data());

			// This fixes UI elements, scoreboard for example.
			const auto party = game::Lobby_GetPartyData(0);
			if (party)
			{
				game::Party_SetMapName(party, map_name.data());
				game::Party_SetGameType(party, gametype.data());
			}
		}

		void set_map_dvars(const std::string& map_name, const std::string& gametype, const int map_index, const bool set_gametype)
		{
			if (set_gametype)
			{
				game::Dvar_SetStringByName("g_gametype", gametype.data());
			}

			game::Dvar_SetStringByName("mapname", map_name.data());
			fastfiles::set_loading_map(map_name);
			if (game::environment::is_multiplayer())
			{
				game::Dvar_SetIntByName("ui_mapname", map_index);
			}
		}

		bool is_active_party_host(game::PartyData* party_data)
		{
			return party_data && game::Party_IsRunning(party_data)
				&& game::Party_AreWeHost(party_data);
		}

		bool is_party_host_ready(game::PartyData* party_data)
		{
			return is_active_party_host(party_data)
				&& !game::Party_IsWaitingForMembers(party_data);
		}

		bool is_unranked_private_match(game::PartyData* party_data)
		{
			return party_data
				&& game::PartySettings_GetPrivateMatch(&party_data->settings) == 1
				&& game::PartySettings_GetRankedMatch(&party_data->settings) == 0;
		}

		bool is_client_map_match(game::PartyData* party_data)
		{
			return client_map_session_active && party_data
				&& game::Party_GetPublicMatch(party_data) == 0
				&& game::PartySettings_GetRankedMatch(&party_data->settings) == 0;
		}

		game::PartyData* get_local_game_lobby()
		{
			auto* local_data = game::Lobby_GetLocalClientData(0);
			return game::Lobby_GetPartyDataFromLocalClient(local_data);
		}

		void enable_online_stats_for_map_match(game::PartyData* game_lobby)
		{
			if (!game::environment::is_multiplayer())
			{
				return;
			}

			// MP's stock connect and storage paths only enable online stats when
			// onlinegame is set and privateMatch is clear. Keep publicMatch clear so
			// this S2x-hosted session remains non-advertised and invite-only.
			game::PartySettings_SetPrivateMatch(&game_lobby->settings, false);
			game::PartySettings_SetPublicMatch(&game_lobby->settings, false);
			game::PartySettings_SetRankedMatch(&game_lobby->settings, false);
		}

		int get_private_match_player_limit()
		{
			if (game::environment::is_multiplayer())
			{
				return custom_match::get_player_limit();
			}

			const auto& mode = game::environment::get_online_mode_info();
			const auto* party_maxplayers = game::Dvar_FindMalleableVar("5321");
			const auto configured_max = party_maxplayers
				? party_maxplayers->current.integer
				: mode.max_players;
			auto max_players = std::clamp(configured_max, 1, mode.max_players);

			const auto hosting_limit = game::Lobby_HowManyPlayersCanWeHost();
			if (hosting_limit > 0)
			{
				max_players = std::min(max_players, hosting_limit);
			}

			return max_players;
		}

		bool validate_client_map_state(const bool server_running)
		{
			if (game::is_local_play())
			{
				console::error(
					"Cannot use map in Local Play. Enter the online Multiplayer or Zombies frontend first.\n");
				return false;
			}

			const auto* onlinegame = game::Dvar_FindMalleableVar("onlinegame");
			if (!onlinegame || !onlinegame->current.enabled)
			{
				console::error(
					"Cannot use map while offline. Enter the online Multiplayer or Zombies frontend first.\n");
				return false;
			}

			if (!server_running && !game::virtual_lobby_loaded())
			{
				console::error(
					"Cannot use map from this screen. Enter the online Multiplayer or Zombies frontend first.\n");
				return false;
			}

			auto* private_party = game::Party_GetPrivatePartyData();
			auto* game_lobby = game::Lobby_GetPartyData(0);

			// The social party sleeps while a game lobby is active, including after a match.
			if (!server_running && !is_party_host_ready(private_party) && !is_party_host_ready(game_lobby))
			{
				console::error(
					"Cannot use map until your online party or game lobby is ready and you are its host.\n");
				return false;
			}

			if (game_lobby && game::Party_IsRunning(game_lobby)
				&& (!game::Party_AreWeHost(game_lobby)
					|| (!is_unranked_private_match(game_lobby)
						&& !is_client_map_match(game_lobby))))
			{
				console::error(
					"Cannot use map from a public, ranked, or joined lobby. Leave it and start an online private match.\n");
				return false;
			}

			return true;
		}

		std::string get_current_mapname()
		{
			const auto* dvar = game::Dvar_FindMalleableVar("mapname");
			if (dvar && dvar->current.string)
			{
				return dvar->current.string;
			}

			return {};
		}

		std::string get_current_gametype()
		{
			const auto& mode = game::environment::get_online_mode_info();
			if (game::environment::is_zombies())
			{
				return std::string{ mode.default_gametype };
			}

			const auto* dvar = game::Dvar_FindMalleableVar("g_gametype");
			if (dvar && dvar->current.string)
			{
				return dvar->current.string;
			}

			return std::string{ mode.default_gametype };
		}

		std::string get_map_session_gametype()
		{
			if (!client_map_session_active || !game::environment::is_multiplayer())
			{
				return {};
			}

			auto* game_lobby = game::Lobby_GetPartyData(0);
			const auto* gametype = game_lobby
				? game::Party_GetGameType(game_lobby)
				: nullptr;
			return gametype ? gametype : "";
		}

		void install_map_lobby_functions()
		{
			const auto lua = ui_scripting::get_globals();
			auto lobby_value = lua.get("Lobby");

			ui_scripting::table lobby{};
			if (lobby_value.is<ui_scripting::table>())
			{
				lobby = lobby_value.as<ui_scripting::table>();
			}
			else
			{
				lua["Lobby"] = lobby;
			}

			lobby["GetMapSessionGameType"] = []
			{
				return get_map_session_gametype();
			};
		}

		std::string get_current_hostname()
		{
			const auto* dvar = game::Dvar_FindMalleableVar("sv_hostname");
			if (dvar && dvar->current.string && dvar->current.string[0])
			{
				return dvar->current.string;
			}

			return "S2x Dedicated Server";
		}

		std::string get_gametype_or_default(const command::params& params,
			const std::string& map_name, bool& set_gametype)
		{
			set_gametype = params.size() >= 3;
			if (set_gametype)
			{
				return params[2];
			}

			const auto& mode = game::environment::get_online_mode_info();
			if (game::environment::is_zombies())
			{
				set_gametype = true;
				return std::string{ mode.default_gametype };
			}

			if (map_name.starts_with("mp_raid_"))
			{
				set_gametype = true;
				return "raid";
			}

			if (map_name.ends_with("_dogfight"))
			{
				set_gametype = true;
				return "dogfight";
			}

			const auto* g_gametype = game::Dvar_FindMalleableVar("g_gametype");
			auto gametype = g_gametype && g_gametype->current.string
				? std::string{ g_gametype->current.string }
				: std::string{ mode.default_gametype };

			const auto lower_gametype = utils::string::to_lower(gametype);
			if (lower_gametype == "hub" || lower_gametype == "zombies"
				|| lower_gametype == "raid" || lower_gametype.starts_with("dogfight"))
			{
				set_gametype = true;
				gametype = "war";
			}

			return gametype;
		}

		bool is_valid_gametype(const std::string& gametype)
		{
			const auto& mode = game::environment::get_online_mode_info();
			
			if (game::environment::is_zombies())
			{
				return utils::string::to_lower(gametype) == mode.default_gametype;
			}

			// The legacy UI cache truncates refs to 11 characters. Keep its fast
			// validation for ordinary refs, but consult the same stock definitions
			// for longer names (notably dogfight_ffa), including client-hosted joins.
			if (gametype.size() > 11)
			{
				return custom_match::is_valid_gametype(gametype);
			}

			return utils::hook::invoke<const char*>(0x6500E0_g, gametype.data()) != gametype.data();
		}

		bool sv_running()
		{
			const auto* dvar = game::Dvar_FindMalleableVar("sv_running");
			return dvar && dvar->current.enabled;
		}

		bool validate_map_and_gametype(const std::string& mapname, const std::string& gametype)
		{
			if (mapname.empty())
			{
				console::error("Connection failed: invalid map.\n");
				return false;
			}

			if (gametype.empty())
			{
				console::error("Connection failed: invalid gametype.\n");
				return false;
			}

			int map_index = 0;
			if (!get_map_index(mapname, map_index))
			{
				console::error("Connection failed: map '%s' is not available locally.\n", mapname.data());
				return false;
			}

			if (game::environment::is_zombies()
				&& !is_valid_gametype(gametype))
			{
				console::error(
					"Connection failed: Zombies servers require gametype 'zombies'.\n");
				return false;
			}

			return true;
		}

		void restart_map()
		{
			*game::sv_map_restart = 1;
			*game::sv_loadScripts = 1;
			*game::sv_migrate = 0;

			game::mp::SV_MapRestart(*game::sv_migrate, *game::sv_loadScripts);
		}

		void start_server_ui()
		{
			if (!queued_map_start)
			{
				return;
			}

			auto map_start = std::move(*queued_map_start);
			queued_map_start.reset();

			int map_index = 0;
			if (!get_map_index(map_start.map_name, map_index))
			{
				client_map_session_active = false;
				listen_map_phase = listen_map_transition_phase::none;
				return;
			}

			*game::sv_migrate = 0;
			party_client::reset();

			// HQ disconnect can leave the frontend loaded with no active local client.
			// CL_MapLoading only connects active clients; without one, CL_InitUI enters
			// the frontend path and waits for memory already released by map startup.
			game::CL_SetLocalClientActive(0, true);

			// Match PartyHost_StartMatch: gameplay owns the roster after launch.
			// Keeping the lobby awake times out followers while they load the map.
			game::Party_Sleep(get_local_game_lobby());

			// Sleeping the game lobby can switch the native map selector to HQ.
			// Apply settings afterward so UI_StartServer and its queued UI_Map read
			// the requested map and gametype, including after returning from a match.
			set_party_map_settings(map_start.map_name, map_start.gametype);
			set_map_dvars(
				map_start.map_name, map_start.gametype,
				map_index, map_start.set_gametype);

			game::UI_StartServer(0);

			if (game::environment::is_multiplayer())
			{
				// UI_StartServer leaves the virtual lobby and selects the match gametype.
				// Set the gameplay party's agent limit before the queued UI_Map allocates agents.
				const auto settings_index = game::Lobby_GetGameSettingsIndex(game::Lobby_GetLocalClientData(0));
				game::mp::SV_AgentGetMaxAgents(settings_index);
			}
		}

		void queue_start_server_ui(const std::string& map_name,
			const std::string& gametype, const bool set_gametype)
		{
			queued_map_start = queued_map_start_t{
				map_name,
				gametype,
				set_gametype,
			};

			game::Cbuf_AddCall(reinterpret_cast<void*>(start_server_ui));
		}

		void configure_online_private_map(const std::string& map_name,
			const std::string& gametype, const int map_index, const bool set_gametype,
			game::PartyData* game_lobby)
		{
			set_party_map_settings(map_name, gametype);
			set_map_dvars(map_name, gametype, map_index, set_gametype);

			// PartyHost_StartParty reads this value when it creates the session, so it
			// must be set before xstartprivatematch rather than repaired after the fact.
			game::Party_SetMaxClients(
				game_lobby, get_private_match_player_limit());
		}

		void publish_online_private_map()
		{
			// Stock UpdatePrivateMatchMaxPlayers republishes the private/public slot
			// split after the game party has been created.
			game::Cbuf_AddText(
				0, "xtogprivateslots; xtogprivateslots; xsessionupdate;\n");

			// This is Engine.SendJoinedLobbyMsgToParty from the stock Custom Match flow.
			game::PartyHost_NotifyPrivateMatchCreated();
		}

		void start_online_private_map(const std::string& map_name,
			const std::string& gametype, const int map_index, const bool set_gametype)
		{
			client_map_session_active = false;

			auto* game_lobby = get_local_game_lobby();
			if (!game_lobby)
			{
				console::error("Unable to access the online game party.\n");
				return;
			}

			// Stock Custom Match sets these fields and its map defaults before
			// xstartprivatematch. CL_Live_StartPrivateMatchHost then stops and wakes the
			// game PartyData, clears its registered session users, rebuilds the session,
			// and calls PartyHost_StartParty. SV_DirectConnect treats a registered-user
			// slot match as a reconnect and otherwise may replace that slot's client.
			// Calling that handler directly keeps map immediate while performing the
			// same party/session initialization the old direct path omitted.
			game::PartySettings_SetPrivateMatch(&game_lobby->settings, true);
			game::PartySettings_SetPublicMatch(&game_lobby->settings, false);
			game::PartySettings_SetRankedMatch(&game_lobby->settings, false);

			game::Cbuf_AddText(0, "exec default_xboxlive.cfg\n");

			configure_online_private_map(
				map_name, gametype, map_index, set_gametype, game_lobby);

			game::CL_Live_StartPrivateMatchHost();

			// Stock host startup activates the game party and enables its match-rules
			// data. MatchRules.SetData rejects the update before this point.
			if (game::environment::is_multiplayer()
				&& !set_match_rules_gametype(gametype))
			{
				console::warn("Unable to update private-match rules for gametype '%s'.\n",
					gametype.data());
			}

			// Create the session through the private-match path first, then expose the
			// stock online-stats state before publishing the PartySettings to clients.
			enable_online_stats_for_map_match(game_lobby);
			publish_online_private_map();

			// Engine.StartServer in the stock LUI flow queues UI_StartServer rather
			// than invoking it in the xstartprivatematch command's frame. UI_StartServer
			// subsequently queues UI_Map, preserving the two-stage stock transition.
			queue_start_server_ui(map_name, gametype, set_gametype);
			client_map_session_active = true;
		}

		void change_listen_map(const std::string& map_name, const std::string& gametype, const bool set_gametype)
		{
			auto* game_lobby = game::Lobby_GetPartyData(0);
			// The game party sleeps during gameplay but still owns the hosted session.
			if (!game_lobby || !utils::hook::invoke<bool>(0x471200_g, game_lobby)
				|| !game::Party_AreWeHost(game_lobby))
			{
				console::error("Unable to access the hosted game party for the map change.\n");
				return;
			}

			listen_map_phase = listen_map_transition_phase::waiting_for_frontend;
			const auto attempt_id = connect_state.attempt_id;
			const auto start_time = std::chrono::steady_clock::now();

			// End the match through the native return-to-lobby path. Leave Game
			// starts host migration and separates the party before the next map.
			game::PartyHost_EndMatch();

			scheduler::schedule([map_name, gametype, set_gametype, attempt_id, start_time]
			{
				if (!is_connection_attempt_current(attempt_id)
					|| listen_map_phase == listen_map_transition_phase::none)
				{
					return scheduler::cond_end;
				}

				if (std::chrono::steady_clock::now() - start_time
					>= listen_map_transition_timeout)
				{
					console::error("Listen map transition to '%s' timed out.\n",
						map_name.data());

					queued_map_start.reset();
					listen_map_phase = listen_map_transition_phase::none;
					return scheduler::cond_end;
				}

				if (listen_map_phase == listen_map_transition_phase::waiting_for_frontend
					&& game::virtual_lobby_loaded() && game::CL_IsLocalClientInGame(0)
					&& is_party_host_ready(game::Lobby_GetPartyData(0)))
				{
					int map_index = 0;
					if (!get_map_index(map_name, map_index))
					{
						listen_map_phase = listen_map_transition_phase::none;
						return scheduler::cond_end;
					}

					listen_map_phase = listen_map_transition_phase::starting;
					start_online_private_map(map_name, gametype, map_index, set_gametype);

					if (!client_map_session_active)
					{
						listen_map_phase = listen_map_transition_phase::none;
						return scheduler::cond_end;
					}
				}

				if (listen_map_phase == listen_map_transition_phase::starting
					&& game::is_server_running()
					&& get_current_mapname() == map_name
					&& get_current_gametype() == gametype)
				{
					listen_map_phase = listen_map_transition_phase::none;
					return scheduler::cond_end;
				}

				return scheduler::cond_continue;
			}, scheduler::pipeline::main);
		}

		void connect_to_server(const game::netadr_s& target, const std::string& mapname,
			const std::string& gametype, const int max_clients, const std::uint64_t attempt_id)
		{
			if (!is_connection_attempt_current(attempt_id))
			{
				return;
			}

			// A map the server named only stays in the arena catalog once we connect to it
			arena::map_registration_scope registration;

			if (!validate_map_and_gametype(mapname, gametype))
			{
				return;
			}

			int map_index = 0;
			if (!get_map_index(mapname, map_index))
			{
				return;
			}

			if (!is_connection_attempt_current(attempt_id))
			{
				return;
			}

			registration.keep();
			party_client::commit_direct_connection();

			const auto& mode = game::environment::get_online_mode_info();
			const auto clamped_max_clients = std::clamp(
				max_clients, mode.minimum_direct_players, mode.max_players);
			game::Dvar_SetIntByName("sv_maxclients", clamped_max_clients);

			console::info(
				"Connecting to %s on map '%s' gametype '%s'\n",
				network::net_adr_to_string(target),
				mapname.data(),
				gametype.data()
			);

			set_party_map_settings(mapname, gametype);
			set_map_dvars(mapname, gametype, map_index, true);

			game::Cbuf_AddText(0, "exec default_xboxlive.cfg\n");

			if (game::environment::is_multiplayer()
				&& !game::environment::is_dedicated())
			{
				set_max_agents(6);
			}

			char session_info[0x100]{};
			auto target_copy = target;

			game::CL_ConnectAndPreloadMap(
				0,
				session_info,
				&target_copy,
				mapname.data(),
				gametype.data()
			);
		}

		bool connect(const game::netadr_s& target, const std::uint64_t attempt_id)
		{
			if (!is_connection_attempt_current(attempt_id))
			{
				return false;
			}

			if (target.type <= game::NA_BAD)
			{
				console::error("Cannot connect to bad address.\n");
				return false;
			}

			if (!game::virtual_lobby_loaded())
			{
				console::error("Cannot connect: virtual lobby is not loaded.\n");
				return false;
			}

			// Replace the saved context with every new target, including direct connects.
			reconnect_session = connect_state.follow_party ? reconnect_session_t{} : reconnect_session_t{
				connect_state.expected_session_id, connect_state.admission
			};

			pending_download_info.reset();
			connect_state.host = target;
			connect_state.challenge = utils::cryptography::random::get_challenge();
			connect_state.host_defined = true;
			connect_state.query_pending = true;

			console::info(
				"Querying server %s...\n",
				network::net_adr_to_string(connect_state.host)
			);

			network::send(connect_state.host, "s2x_getInfo", connect_state.challenge
				+ (connect_state.expected_session_id.empty() ? "" : " " + connect_state.expected_session_id));

			const auto challenge = connect_state.challenge;
			if (connect_state.follow_party)
			{
				const auto query = challenge + " " + connect_state.expected_session_id;
				scheduler::schedule([target, challenge, query, attempt_id, retries = 0]() mutable
				{
					if (!connect_state.query_pending || connect_state.challenge != challenge
						|| !party_client::is_party_follow_current(attempt_id) || retries++ == 4)
					{
						return scheduler::cond_end;
					}

					network::send(target, "s2x_getInfo", query);
					return scheduler::cond_continue;
				}, scheduler::main, 1s);
			}

			scheduler::once([target, challenge, attempt_id]()
			{
				if (!is_connection_attempt_current(attempt_id)
					|| !connect_state.query_pending || connect_state.challenge != challenge
					|| !is_matching_ip_endpoint(connect_state.host, target))
				{
					return;
				}

				console::error("Connection query timed out.\n");

				const auto follow_party = connect_state.follow_party;
				clear_pending_connect_query();
				download::connection_failed();

				if (follow_party)
				{
					party_client::cancel_pending_connection();
				}
			}, scheduler::pipeline::main, 10s);

			return true;
		}

		void connect(const game::netadr_s& target)
		{
			connect(target, invalidate_connection_attempt());
		}

		void restore_reconnect_session()
		{
			if (reconnect_session.session_id.empty())
			{
				return;
			}

			connect_state.expected_session_id = reconnect_session.session_id;
			connect_state.admission = reconnect_session.admission;
		}

		void reconnect()
		{
			if (!connect_state.host_defined)
			{
				console::info("Cannot reconnect: no previous server.\n");
				return;
			}

			const auto attempt_id = invalidate_connection_attempt();
			connect_state.reconnecting = true;
			restore_reconnect_session();
			connect(connect_state.host, attempt_id);
		}

		void cl_connect_stub()
		{
			const auto argc = game::Cmd_Argc();

			if (argc == 2 && !game::is_local_play())
			{
				const auto* address_string = game::Cmd_Argv(1);

				game::netadr_s target{};
				if (!game::NET_StringToAdr(address_string, &target))
				{
					console::error("Invalid address: %s\n", address_string);
					return;
				}

				target.localNetID = game::NS_SERVER;
				target.addrHandleIndex = 0;

				connect(target);
				return;
			}

			cancel_pending_connection();

			if (argc >= 8)
			{
				party_client::reset();
			}

			cl_connect_hook.invoke<void>();
		}

		void prepare_disconnect()
		{
			invalidate_connection_attempt();
			fastfiles::set_loading_map({});
			download::leave_session();
			client_map_session_active = false;
		}

		void disconnect_command_stub()
		{
			prepare_disconnect();

			if (!game::environment::is_dedicated() && game::environment::is_multiplayer()
				&& game::virtual_lobby_loaded() && get_current_mapname() == headquarters::map_name)
			{
				// Raw disconnect leaves HQ's virtual lobby loaded with no client to render it.
				// Use the native xstophub handler, as the HQ Exit menu does, to also unload
				// the virtual lobby and restore the main menu.
				game::CL_Live_StopHub();
			}
			else
			{
				disconnect_command_hook.invoke<void>();
			}

			party_client::reset();
		}

		void start_map(const command::params& params)
		{
			if (mods::is_changing())
			{
				const auto text = params.join(0);
				const auto attempt_id = connect_state.attempt_id;
				scheduler::schedule([text, attempt_id]
				{
					if (!is_connection_attempt_current(attempt_id))
					{
						return scheduler::cond_end;
					}

					if (mods::is_changing())
					{
						return scheduler::cond_continue;
					}

					start_map(command::params{ text });
					return scheduler::cond_end;
				}, scheduler::main);

				return;
			}

			if (params.size() < 2)
			{
				console::info("usage: map <mapname> [gametype]: loads a map with an optional gametype\n");
				return;
			}

			if (queued_map_start
				|| listen_map_phase != listen_map_transition_phase::none)
			{
				console::error("A map transition is already in progress.\n");
				return;
			}

			const auto map_name = utils::string::to_lower(params[1]);
			bool set_gametype{};
			auto gametype = get_gametype_or_default(params, map_name, set_gametype);
			const bool has_gametype = params.size() >= 3;

			// A dedicated override retains its name only. Keep the current match registered until the switch.
			arena::map_registration_scope registration;

			if (!validate_map_and_gametype(map_name, gametype))
			{
				return;
			}

			if (has_gametype && !is_valid_gametype(gametype))
			{
				console::error("Gametype '%s' is not available locally.\n", gametype.data());
				return;
			}

			int map_index = 0;
			if (!get_map_index(map_name, map_index))
			{
				return;
			}

			const auto server_running = game::is_server_running();
			const auto is_dedicated = game::environment::is_dedicated();
			if (!is_dedicated && !validate_client_map_state(server_running))
			{
				return;
			}

			if (is_dedicated && (server_running || dedicated_party::is_active()))
			{
				if (!dedicated_party::set_next_match(map_name, gametype))
				{
					console::error("Dedicated party lifecycle is not active.\n");
					return;
				}

				return;
			}

			if (!is_dedicated)
			{
				cancel_pending_connection();
				registration.keep();
			}

			if (server_running && get_current_mapname() == map_name
				&& (!set_gametype || get_current_gametype() == gametype))
			{
				restart_map();
				return;
			}

			if (!is_dedicated && server_running)
			{
				change_listen_map(map_name, gametype, set_gametype);
				return;
			}

			if (is_dedicated)
			{
				if (!dedicated_party::set_next_match(map_name, gametype))
				{
					console::error("Unable to queue the dedicated match override.\n");
					return;
				}

				if (!game::virtual_lobby_loaded())
				{
					console::info(
						"Queued dedicated map override until the virtual lobby is loaded.\n");
					return;
				}

				dedicated_party::start();
				return;
			}

			console::info("Starting map '%s' index %d gametype '%s'\n",
				map_name.data(),
				map_index,
				gametype.data());

			start_online_private_map(map_name, gametype, map_index, set_gametype);
		}

		int get_match_capacity(const int limit)
		{
			return *game::sv_maxclients > 0 ? std::min(*game::sv_maxclients, limit) : limit;
		}

		struct client_counts
		{
			int clients = 0;
			int bots = 0;
		};

		client_counts get_match_client_counts(const int max_clients)
		{
			client_counts counts{};
			const auto* clients = *game::mp::svs_clients;
			if (!clients)
			{
				return counts;
			}

			const auto limit = std::clamp(*game::sv_maxclients, 0, max_clients);
			for (int i = 0; i < limit; ++i)
			{
				const auto& client = clients[i];
				// Match the native SV_ConnectionlessPacket getinfo count (0x6DEFCD).
				if (client.state < 3)
				{
					continue;
				}

				++counts.clients;
				if (client.testClient != 0)
				{
					++counts.bots;
				}
			}

			return counts;
		}

		bool get_custom_lobby_connect_info(party::session::connect_info& info)
		{
			auto* lobby = get_hosted_custom_lobby();
			if (!lobby)
			{
				return false;
			}

			const auto* session = utils::hook::invoke<game::SessionData*>(0x470F50_g, lobby);
			if (!session || !session->sessionId)
			{
				return false; // Host creation/teardown has not produced a usable session.
			}

			info.session = party::session::describe(*session);
			info.map_name = game::Party_GetMapName(lobby);
			info.gametype = game::Party_GetGameType(lobby);
			info.max_players = utils::hook::invoke<int>(0x197110_g, lobby);
			info.player_count = 0;
			for (auto member_index = 0; member_index < static_cast<int>(std::size(lobby->members)); ++member_index)
			{
				info.player_count += game::Party_IsMemberUIVisible(lobby, member_index) != 0;
			}
			info.match_running = game::is_server_running();
			info.type = session::kind::custom;
			return party::session::valid_descriptor(info.session)
				&& !info.map_name.empty() && !info.gametype.empty()
				&& info.max_players > 0
				&& info.max_players <= game::environment::get_online_mode_info().max_players;
		}

		bool start_invite_frontend(bool& signin_requested)
		{
			if (!*game::databaseCompletedEvent2 || !*game::hks::lui_lua_state)
			{
				return false;
			}

			game::LUI_EnterCriticalSection();
			const auto unlock = utils::finally(game::LUI_LeaveCriticalSection);

			try
			{
				const auto lua = ui_scripting::get_globals();
				const auto engine = lua.get("Engine").as<ui_scripting::table>();
				const auto controller = game::CL_ControllerIndexFromClientNum(0);
				if (!engine.get("IsProfileSignedIn")(controller)[0].as<bool>())
				{
					return false;
				}

				// mp_main_menu_uc's online Play flow also prepares profile data and
				// closes the title menus. Starting virtuallobby alone leaves their
				// loading screen over an otherwise active local client.
				if (!signin_requested)
				{
					signin_requested = true;
					engine.get("ExecNow")("resetSplitscreenSignIn", controller);
					engine.get("SetVlobbyToHub")(true);
					engine.get("ExecNow")("forcenosplitscreencontrol main_XBOXLIVE_1", controller);
					if (!engine.get("UserCanAccessMPLiveMenu")(controller)[0].as<bool>())
					{
						engine.get("Exec")("xrequirelivesignin", controller);
						lua.get("SetWaitingForNetworkType")(
							lua.get("WaitingForNetworkType").as<ui_scripting::table>().get("Online"), controller);
					}
				}

				const auto access = engine.get("UserCanAccessMPLiveMenu")(controller);
				if (!access[0].as<bool>())
				{
					return false;
				}

				engine.get("ExecNow")("forcenosplitscreencontrol main_XBOXLIVE_3", controller);
				engine.get("SetOnlineGame")(true);
				engine.get("SetSystemLink")(false);
				engine.get("SetSplitScreen")(false);
				engine.get("SetGameIsPrivateMatch")(false);
				engine.get("SetGameIsRankedMatch")(false);
				lua.get("AAR").as<ui_scripting::table>().get("ClearAAR")();
				engine.get("CacheUserDataForController")(controller);
				lua.get("LUI").as<ui_scripting::table>().get("FlowManager")
					.as<ui_scripting::table>().get("RequestCloseAllMenus")();
				engine.get("Exec")("virtuallobby");
				return true;
			}
			catch (const std::exception& e)
			{
				console::warn("[party] Unable to prepare online play: %s\n", e.what());
				return false;
			}
		}

		std::string build_info_response(utils::info_string& info, const std::string& command)
		{
			// network::send adds the four-byte marker, command and separator.
			const auto limit = network::routing::max_payload_size - 5 - command.size();
			auto body = info.build();
			if (body.size() > limit && !info.get("sv_wwwBaseUrl").empty())
			{
				info.set("sv_wwwBaseUrl", deferred_download_url);
				info.remove("content_mod_paths");
				info.remove("content_map_paths");
				body = info.build();
			}

			if (body.size() > limit && !info.get("content_map_preview").empty())
			{
				// Artwork must never crowd out the connection descriptor.
				info.remove("content_map_preview");
				body = info.build();
			}

			if (body.size() > limit)
			{
				info.remove("sv_hostname");
				auto hostname = info.get("hostname");
				info.set("hostname", "");
				body = info.build();
				if (body.size() > limit)
				{
					console::warn("[party] Server info exceeds the packet limit.\n");
					return {};
				}

				auto length = std::min(hostname.size(), limit - body.size());
				while (length && length < hostname.size() && (hostname[length] & 0xC0) == 0x80)
				{
					--length;
				}

				info.set("hostname", hostname.substr(0, length));
				body = info.build();
			}

			return body;
		}

		void send_info_response(const game::netadr_s& from, std::string_view data, const std::string& response_command)
		{
			// The challenge is optional: rcon tools such as IW4MAdmin send a bare "s2x_getInfo\0".
			while (!data.empty() && data.back() == '\0')
			{
				data.remove_suffix(1);
			}

			if (data.size() > 128)
			{
				return;
			}

			std::string requested_session;
			if (const auto separator = data.find(' '); separator != std::string_view::npos)
			{
				requested_session = utils::string::to_lower(std::string{data.substr(separator + 1)});
				if (!invite::valid_session(requested_session))
				{
					return;
				}

				data = data.substr(0, separator);
			}

			utils::info_string info{};

			auto mapname = get_current_mapname();
			auto gametype = get_current_gametype();
			const auto hostname = get_current_hostname();
			const auto& mode = game::environment::get_online_mode_info();
			auto max_clients = get_match_capacity(mode.max_players);
			const auto gameplay_running = game::is_server_running();
			auto match_running = gameplay_running;

			party::session::connect_info party_connect_info{};
			const auto has_social_session = !requested_session.empty()
				&& get_invite_connect_info(party_connect_info)
				&& party_connect_info.type == session::kind::social
				&& requested_session == utils::string::to_lower(party_connect_info.session.session_id);
			const auto has_hq_session = !has_social_session && headquarters::get_connect_info(party_connect_info);
			if (headquarters::is_host() && !has_hq_session && !has_social_session)
			{
				return; // A loading/stopped HQ is not a direct-connect game server.
			}

			const auto has_dedicated_session = !has_social_session && !has_hq_session
				&& dedicated_party::get_connect_info(party_connect_info);
			const auto has_custom_session = !has_social_session && !has_hq_session && !has_dedicated_session
				&& get_custom_lobby_connect_info(party_connect_info);
			const auto has_party_session = has_social_session || has_hq_session || has_dedicated_session || has_custom_session;
			if (!requested_session.empty() && (!has_party_session
				|| requested_session != utils::string::to_lower(party_connect_info.session.session_id)))
			{
				return;
			}
			if (has_party_session)
			{
				mapname = party_connect_info.map_name;
				gametype = party_connect_info.gametype;
				max_clients = party_connect_info.max_players;
				match_running = party_connect_info.match_running;
			}

			client_counts counts{};
			if (gameplay_running && !has_hq_session && !has_social_session)
			{
				// Party membership omits match bots. Count both from the gameplay slots.
				counts = get_match_client_counts(max_clients);
			}
			else if (has_party_session)
			{
				// Frontend actors and old map slots are not current match players.
				counts.clients = std::clamp(party_connect_info.player_count, 0, max_clients);
			}

			if (!data.empty())
			{
				info.set("challenge", std::string{ data });
			}
			info.set("gamename", "S2");
			info.set("mode", std::string{ mode.token });
			info.set("hostname", hostname);
			info.set("sv_hostname", hostname);
			info.set("mapname", mapname);
			info.set("gametype", gametype);
			info.set("clients", std::to_string(counts.clients));
			info.set("bots", std::to_string(counts.bots));
			info.set("sv_maxclients", std::to_string(max_clients));
			info.set("sv_running", match_running ? "1" : "0");
			info.set("protocol", std::to_string(PROTOCOL));
			info.set("s2x", "1");

			if (response_command == "s2x_infoResponse" && (has_party_session || gameplay_running))
			{
				content_server::append_info(info, mapname);
			}

			if (has_party_session && response_command == "s2x_infoResponse")
			{
				info.set("party_session", has_social_session ? "4" : has_hq_session ? "3" : has_custom_session ? "2" : "1");
				info.set("session_host", party_connect_info.session.host_address);
				info.set("session_key", party_connect_info.session.key);
				info.set("session_id", party_connect_info.session.session_id);
				info.set("party_mapname", party_connect_info.map_name);
				info.set("party_gametype", party_connect_info.gametype);
				if (has_dedicated_session || has_custom_session)
				{
					info.set("party_content_revision", content_server::get_launch_revision(info));
				}

				if (has_dedicated_session)
				{
					info.set("party_match_sequence",
						std::to_string(party_connect_info.match_sequence));
				}
			}

			const auto body = build_info_response(info, response_command);
			if (!body.empty())
			{
				network::send(from, response_command, body, '\n');
			}
		}
	}

	bool set_match_rules_gametype(const std::string& gametype)
	{
		if (!*game::hks::lui_lua_state)
		{
			return false;
		}

		game::LUI_EnterCriticalSection();

		bool success = false;
		try
		{
			const auto match_rules_value = ui_scripting::get_globals().get("MatchRules");
			if (match_rules_value.is<ui_scripting::table>())
			{
				const auto set_data = match_rules_value.as<ui_scripting::table>().get("SetData");
				if (set_data.is<ui_scripting::function>())
				{
					const auto result = set_data("gametype", gametype);
					success = !result.empty() && result[0].is<bool>() && result[0].as<bool>();
				}
			}
		}
		catch (const std::exception& e)
		{
			console::error("Failed to update match rules: %s\n", e.what());
		}

		game::LUI_LeaveCriticalSection();
		return success;
	}

	game::netadr_s& get_target()
	{
		return connect_state.host;
	}

	bool is_connection_attempt_current(const std::uint64_t attempt_id)
	{
		return connect_state.attempt_id == attempt_id;
	}

	std::shared_ptr<const std::uint64_t> track_connection_attempt()
	{
		// A queued join owns its attempt until it hands off to a query, download or native join.
		auto attempt = queued_connection.lock();
		if (!attempt)
		{
			attempt = std::make_shared<const std::uint64_t>(connect_state.attempt_id);
			queued_connection = attempt;
		}

		return attempt;
	}

	bool has_pending_connection()
	{
		return connect_state.query_pending || download::active() || !queued_connection.expired();
	}

	void cancel_pending_connection()
	{
		invalidate_connection_attempt();
	}

	void queue_connect(std::string address)
	{
		invalidate_connection_attempt();

		scheduler::once([address = std::move(address), attempt = track_connection_attempt()]
		{
			if (!is_connection_attempt_current(*attempt))
			{
				return;
			}

			game::netadr_s target{};
			if (!game::NET_StringToAdr(address.data(), &target))
			{
				console::error("Invalid address: %s\n", address.data());
				return;
			}

			target.localNetID = game::NS_SERVER;
			target.addrHandleIndex = 0;
			connect(target, *attempt);
		}, scheduler::pipeline::main);
	}

	std::uint64_t get_connection_attempt_id()
	{
		return connect_state.attempt_id;
	}

	bool join_admission::use_presence() const
	{
		return friend_join || (expires && static_cast<std::uint64_t>(std::time(nullptr)) >= expires);
	}

	void rejoin_for_map_rotation(const game::netadr_s& host, const session::kind kind, const std::string& session_id,
		const std::string& map, const join_admission& admission)
	{
		invalidate_connection_attempt();
		connect_state.rotation_session_id = session_id;
		connect_state.rotation_kind = kind;
		connect_state.reconnecting = true;
		if (kind == session::kind::custom)
		{
			connect_state.expected_session_id = session_id;
			connect_state.admission = admission;
		}

		download::begin_map_rotation(network::net_adr_to_string(host), map);

		const auto deadline = std::chrono::steady_clock::now() + 90s;
		scheduler::schedule([host, attempt = track_connection_attempt(), deadline]
		{
			if (!is_connection_attempt_current(*attempt))
			{
				return scheduler::cond_end;
			}

			if (game::virtual_lobby_loaded() && game::CL_IsLocalClientInGame(0))
			{
				connect(host, *attempt);
				return scheduler::cond_end;
			}

			if (std::chrono::steady_clock::now() >= deadline)
			{
				download::connection_failed("Timed out returning to the lobby for the next map. Please join the server again.");
				return scheduler::cond_end;
			}

			return scheduler::cond_continue;
		}, scheduler::main, 100ms);
	}

	std::string get_current_session_id(const int party_type)
	{
		const auto* lobby = game::Lobby_GetPartyData(party_type);

		if (!lobby || !utils::hook::invoke<bool>(0x471200_g, lobby))
		{
			return {};
		}

		const auto* session = utils::hook::invoke<const game::SessionData*>(0x470F50_g, lobby);

		if (!session || !session->sessionId)
		{
			return {};
		}

		std::array<char, 17> id{};
		game::Session_IdToString(session->sessionId, id.data());
		return utils::string::to_lower(id.data());
	}

	bool has_session(const std::string_view session_id)
	{
		const auto expected = utils::string::to_lower(std::string{session_id});
		if (expected.empty())
		{
			return false;
		}

		for (auto* party_data : {game::Lobby_GetPartyData(0), game::Party_GetPrivatePartyData(),
			game::Lobby_GetPartyData(headquarters::party_type)})
		{
			if (party_data && party_data->session && utils::hook::invoke<bool>(0x471200_g, party_data)
				&& expected == utils::string::to_lower(session::describe(*party_data->session).session_id))
			{
				return true;
			}
		}

		return false;
	}

	game::PartyData* get_hosted_custom_lobby()
	{
		if (!game::environment::uses_multiplayer_binary() || game::environment::is_dedicated() || game::is_local_play())
		{
			return nullptr;
		}

		// Party_IsRunning clears during gameplay. In-party and host ownership remain valid.
		auto* lobby = game::Lobby_GetPartyData(0);
		return lobby && utils::hook::invoke<bool>(0x471200_g, lobby) && game::Party_AreWeHost(lobby)
			&& (is_unranked_private_match(lobby) || is_client_map_match(lobby)) ? lobby : nullptr;
	}

	game::PartyData* get_invite_connect_info(session::connect_info& info)
	{
		if (!game::environment::uses_multiplayer_binary() || game::environment::is_dedicated()
			|| game::is_local_play())
		{
			return nullptr;
		}

		if (get_custom_lobby_connect_info(info))
		{
			return game::Lobby_GetPartyData(0);
		}

		// Native Custom Match startup suspends the social party. Its session ID
		// stays valid for existing members, but it no longer accepts new joins.
		auto* party_data = game::Party_GetPrivatePartyData();
		if (!party_data || !party_data->session || !party_data->session->sessionId
			|| !game::Party_IsRunning(party_data) || !game::Party_AreWeHost(party_data))
		{
			return nullptr;
		}

		info = {};
		info.type = session::kind::social;
		info.session = session::describe(*party_data->session);
		info.max_players = utils::hook::invoke<int>(0x197110_g, party_data);
		for (auto member = 0; member < static_cast<int>(std::size(party_data->members)); ++member)
		{
			info.player_count += game::Party_IsMemberUIVisible(party_data, member) != 0;
		}

		return session::valid_descriptor(info.session) && info.max_players > 0
			&& info.max_players <= session::get_player_limit(session::kind::social)
			? party_data : nullptr;
	}

	void queue_session_join(std::string address, std::string session_id, const std::uint64_t expires,
		const bool friend_join, const std::uint32_t discord_token, const bool follow_party)
	{
		if (has_session(session_id))
		{
			return;
		}

		const auto in_game = game::CL_IsLocalClientInGame(0);
		const auto needs_frontend = !game::virtual_lobby_loaded() && !in_game;
		const auto needs_disconnect = !game::virtual_lobby_loaded() && in_game;

		// The invite and the deferred mod restore must belong to the same attempt.
		if (needs_disconnect)
		{
			prepare_disconnect();
			party_client::reset();
		}
		else
		{
			invalidate_connection_attempt();
		}

		const auto deadline = std::chrono::steady_clock::now() + 90s;

		scheduler::schedule([address = std::move(address), session_id = std::move(session_id), attempt = track_connection_attempt(), deadline,
			expires, friend_join, discord_token, follow_party, start_frontend = needs_frontend, signin_requested = false]() mutable
		{
			const auto attempt_id = *attempt;
			// A previous native join can finish while this invite is queued.
			if (!is_connection_attempt_current(attempt_id)
				|| has_session(session_id)
				|| (follow_party && !party_client::is_party_follow_current(attempt_id)))
			{
				return scheduler::cond_end;
			}

			const auto now = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
				std::chrono::system_clock::now().time_since_epoch()).count());

			if (std::chrono::steady_clock::now() >= deadline || now >= expires)
			{
				console::error("[party] Invite timed out waiting for the frontend.\n");
				return scheduler::cond_end;
			}

			if (game::is_local_play())
			{
				return scheduler::cond_end;
			}

			if (!game::virtual_lobby_loaded())
			{
				if (start_frontend && start_invite_frontend(signin_requested))
				{
					start_frontend = false;
				}

				return scheduler::cond_continue;
			}

			// virtualLobby_Loaded is set before the local client reaches CA_ACTIVE.
			if (!game::CL_IsLocalClientInGame(0) || mods::is_changing())
			{
				return scheduler::cond_continue;
			}

			game::netadr_s target{};

			if (!game::NET_StringToAdr(address.c_str(), &target) || target.type != game::NA_IP)
			{
				return scheduler::cond_end;
			}

			target.localNetID = game::NS_SERVER;
			target.addrHandleIndex = 0;
			connect_state.expected_session_id = session_id;
			connect_state.admission = { friend_join || follow_party, friend_join ? 0 : discord_token, expires };
			connect_state.follow_party = follow_party;
			connect(target, attempt_id);

			return scheduler::cond_end;
		}, scheduler::main, 100ms);

		if (needs_disconnect)
		{
			// Native CL_Disconnect_f leaves gameplay through Com_Error/longjmp.
			// Queue the invite after cancellation but before that non-returning call.
			disconnect_command_hook.invoke<void>();
		}
	}

	void execute_internal_connect(const internal_connect_request& request)
	{
		if (!is_connection_attempt_current(request.attempt_id)
			|| !party_client::is_pending_internal_connect(request.session.session_id, request.attempt_id))
		{
			return;
		}

		// The session may also change while the server's info response is in flight.
		// Only consume redundant invitations; explicit reconnects still proceed.
		if (request.custom_invite && has_session(request.session.session_id))
		{
			cancel_pending_connection();
			return;
		}

		const std::string connect_command = utils::string::va(
			"connect %s %s %s 0 0 %s %s",
			request.session.host_address.data(),
			request.session.key.data(),
			request.session.session_id.data(),
			request.map_name.data(),
			request.gametype.data()
		);

		const command::params connect_params{ connect_command };
		cl_connect_hook.invoke<void>();
	}

	bool resolve_map_index(const std::string& map_name, int& map_index)
	{
		return get_map_index(map_name, map_index);
	}

	bool validate_gametype(const std::string& gametype)
	{
		return is_valid_gametype(gametype);
	}

	void apply_map_settings(const std::string& map_name, const std::string& gametype, const int map_index)
	{
		set_party_map_settings(map_name, gametype);
		set_map_dvars(map_name, gametype, map_index, true);
	}

	std::string loaded_map_name()
	{
		return get_current_mapname();
	}

	std::string loaded_gametype()
	{
		return get_current_gametype();
	}

	bool server_running()
	{
		return sv_running();
	}

	dedicated_server_status get_dedicated_server_status()
	{
		dedicated_server_status status{};
		status.hostname = get_current_hostname();

		if (!headquarters::is_host() && game::is_server_running())
		{
			status.map_name = get_current_mapname();
			status.gametype = get_current_gametype();
			status.max_players = get_match_capacity(game::environment::get_online_mode_info().max_players);
			status.match_running = true;

			const auto counts = get_match_client_counts(status.max_players);
			status.players = counts.clients;
			status.bots = counts.bots;
			return status;
		}

		// In the lobby and HQ, gameplay slots can contain local actors or the previous match.
		session::connect_info info{};
		if (headquarters::get_connect_info(info) || dedicated_party::get_connect_info(info))
		{
			status.map_name = std::move(info.map_name);
			status.gametype = std::move(info.gametype);
			status.max_players = info.max_players;
			status.players = std::clamp(info.player_count, 0, info.max_players);
			status.match_running = info.match_running;
		}

		return status;
	}

	int get_connected_client_count()
	{
		int count = 0;
		auto* clients = *game::mp::svs_clients;

		if (!clients)
		{
			return 0;
		}

		for (int i = 0; i < *game::sv_maxclients; ++i)
		{
			const auto& client = clients[i];

			if (client.state != 0)
			{
				++count;
			}
		}

		return count;
	}

	int get_available_match_slots()
	{
		return std::max(0,
			game::environment::get_online_mode_info().max_players - get_connected_client_count());
	}

	class component final : public multiplayer_component
	{
	public:
		void post_unpack() override
		{
			if (game::environment::is_multiplayer())
			{
				// Enables the stock Change Team pause-menu action in Multiplayer.
				change_team_enabled = game::Dvar_RegisterBool(
					"3193", true, game::DVAR_FLAG_READ);

				// Dedicated and map-command games use online stats, so the public match path
				// locks sessionTeam to the lobby assignment. Let GSC select the team and
				// mirror it back to PartyData, including FFA-to-team-mode transitions.
				// The stubs preserve stock behavior outside these hosted sessions.
				utils::hook::call(0x546128_g, has_assigned_team_stub);
				utils::hook::call(0x546194_g, update_session_team_stub);
			}

			if (game::environment::is_zombies())
			{
				// Restriction index 3 is the Zombies-wave limit. Bypass its two
				// readers for both listen and dedicated hosts: PartyHost admission
				// emits pa_joinfailed 49 (XBOXLIVE_CANTJOINSESSION_ZOMBIES_WAVE),
				// while the session update also marks the lobby unjoinable.
				utils::hook::call(0x486AD6_g, party_join_is_blocked_by_zombies_wave_stub);
				utils::hook::call(0x29BAC6_g, party_join_is_blocked_by_zombies_wave_stub);
			}

			cl_connect_hook.create(game::CL_Connect, cl_connect_stub);
			disconnect_command_hook.create(game::CL_Disconnect_f, disconnect_command_stub);
			if (!game::environment::is_dedicated())
			{
				ui_scripting::on_start(install_map_lobby_functions);
			}

			command::add("map_restart", []()
			{
				restart_map();
			});

			command::add("fast_restart", []()
			{
				game::SV_FastRestart_f();
			});

			command::add("map", [](const command::params& params)
			{
				start_map(params);
			});

			command::add("reconnect", [](const command::params&)
			{
				reconnect();
			});

			network::on("s2x_getInfo", [](const game::netadr_s& from, const std::string_view& data)
			{
				send_info_response(from, data, "s2x_infoResponse");
			});

			network::on("getinfo", [](const game::netadr_s& from, const std::string_view& data)
			{
				send_info_response(from, data, "infoResponse");
			});

			const auto handle_info_response = [](const game::netadr_s& from, const utils::info_string& info)
			{
				const auto connection = connect_state;
				const auto challenge = info.get("challenge");
				const auto connect_response = connection.query_pending && connection.host_defined
					&& challenge == connection.challenge && is_matching_ip_endpoint(from, connection.host);
				if (connect_response)
				{
					if (pending_download_info && info.get("sv_wwwBaseUrl") == deferred_download_url)
					{
						return;
					}

					clear_pending_connect_query();
				}

				if (party_client::try_handle_sync_response(from, info, challenge))
				{
					return;
				}

				if (!connect_response)
				{
					return;
				}

				const auto attempt_id = connection.attempt_id;
				auto restore_on_failure = utils::finally([attempt_id]
				{
					if (is_connection_attempt_current(attempt_id) && !download::active())
					{
						download::connection_failed();
					}
				});

				int protocol{};
				if (!parse_info_int(info.get("protocol"), 0, std::numeric_limits<int>::max(), protocol)
					|| protocol != PROTOCOL)
				{
					console::error("Connection failed: invalid protocol.\n");
					return;
				}

				const auto gamename = info.get("gamename");
				if (gamename != "S2")
				{
					console::error("Connection failed: invalid gamename '%s'.\n", gamename.data());
					return;
				}

				const auto& mode = game::environment::get_online_mode_info();
				const auto server_mode = info.get("mode");
				if (server_mode != mode.token)
				{
					console::error(
						"Connection failed: server mode '%s' does not match client mode '%s'.\n",
						server_mode.empty() ? "<missing>" : server_mode.data(),
						mode.token.data());
					return;
				}

				const auto session_kind = party::session::classify(info.get("party_session"));

				const auto rotation = !connection.rotation_session_id.empty();
				if (rotation && (session_kind != connection.rotation_kind
					|| info.get("session_id") != connection.rotation_session_id))
				{
					download::connection_failed("The server's session changed during map rotation. Please join it again.");
					return;
				}

				if (!connection.expected_session_id.empty())
				{
					const auto invite_session = session_kind == party::session::kind::custom
						|| session_kind == party::session::kind::social;
					const auto follow_session = connection.follow_party
						&& (session_kind == party::session::kind::dedicated
							|| session_kind == party::session::kind::headquarters);
					const auto session_matches = utils::string::to_lower(info.get("session_id"))
						== utils::string::to_lower(connection.expected_session_id);

					if ((!invite_session && !follow_session) || !session_matches)
					{
						console::error("Connection failed: this party invite is no longer valid.\n");
						return;
					}
				}

				const auto player_limit = party::session::get_player_limit(session_kind);
				int client_count{};
				int bot_count{};
				int max_clients{};
				if (!parse_info_int(info.get("clients"), 0, player_limit, client_count)
					|| !parse_info_int(info.get("bots"), 0, player_limit, bot_count)
					|| !parse_info_int(info.get("sv_maxclients"), 1, player_limit, max_clients)
					|| client_count > max_clients || bot_count > client_count)
				{
					console::error("Connection failed: invalid server player counts.\n");
					return;
				}

				const auto mapname = content::map_id_for_mode(info.get("mapname"), mode.token);
				const auto gametype = info.get("gametype");
				const auto social = session_kind == party::session::kind::social;
				if (!social && (mapname.empty() || gametype.empty()
					|| (game::environment::is_zombies() && !validate_gametype(gametype))))
				{
					console::error("Connection failed: invalid session or map.\n");
					return;
				}

				std::optional<party_client::hosted_session> hosted;
				if (session_kind != party::session::kind::none)
				{
					hosted = party_client::read_hosted_session(info, session_kind, max_clients, attempt_id, connection.follow_party);
					if (!hosted)
					{
						return;
					}
				}
				else if (info.get("sv_running") != "1")
				{
					console::error("Connection failed: server is not running.\n");
					return;
				}

				if (!social && session_kind != party::session::kind::custom)
				{
					reconnect_session = {};
				}

				console::info("[party] validated server response from %s.\n", network::net_adr_to_string(from));

				if (info.get("sv_wwwBaseUrl") == deferred_download_url && info.get("content_version") == content::protocol_version)
				{
					// Keep the validated descriptor and the original query deadline while fetching the URL.
					connect_state = connection;
					pending_download_info = info;
					restore_on_failure.cancel();
					network::send(from, "s2x_getContentUrl", challenge);
					scheduler::schedule([from, challenge, attempt_id]
					{
						if (!pending_download_info || connect_state.challenge != challenge || !is_connection_attempt_current(attempt_id))
						{
							return scheduler::cond_end;
						}

						network::send(from, "s2x_getContentUrl", challenge);
						return scheduler::cond_continue;
					}, scheduler::main, 1s);
					return;
				}

				if (rotation && info.get("content_map").empty() && info.get("content_mod").empty() && !fastfiles::map_exists(mapname))
				{
					download::connection_failed("The server switched to " + mapname
						+ " and does not offer it for download. Install the map to rejoin.");
					return;
				}

				if (download::prepare_join(info, attempt_id, from, [connection, from, attempt_id]
				{
					if (!is_connection_attempt_current(attempt_id))
					{
						return;
					}

					// Query again with the original invitation context and a fresh challenge.
					// Never replay a session descriptor captured before a long download.
					connect_state = connection;
					party_client::resume_content_join(attempt_id);
					if (!connect(from, attempt_id))
					{
						clear_pending_connect_query();
						download::connection_failed();
					}
				}))
				{
					// Content handling can start a fresh query before returning.
					restore_on_failure.cancel();
					return;
				}

				if (rotation && !fastfiles::map_exists(mapname))
				{
					download::connection_failed("The required map " + mapname + " is still unavailable. Please check its files.");
					return;
				}

				if (hosted)
				{
					const auto custom_invite = !connection.expected_session_id.empty()
						&& !connection.follow_party && !connection.reconnecting;
					party_client::join(from, *hosted, attempt_id, connection.admission, custom_invite, connection.follow_party,
						rotation && session_kind == party::session::kind::dedicated);
					restore_on_failure.cancel();
					return;
				}

				{
					// Only validates the map, connect_to_server registers it again when it connects
					arena::map_registration_scope registration;
					if (!validate_map_and_gametype(mapname, gametype))
					{
						return;
					}
				}

				console::info(
					"Server response from %s: map='%s' gametype='%s' clients=%i/%i\n",
					network::net_adr_to_string(from),
					mapname.data(),
					gametype.data(),
					client_count,
					max_clients
				);

				auto target = from;
				restore_on_failure.cancel();

				scheduler::once([target, mapname, gametype, max_clients, attempt = track_connection_attempt()]
				{
					if (!is_connection_attempt_current(*attempt))
					{
						return;
					}

					if (game::virtual_lobby_loaded())
					{
						console::info("Leaving virtual lobby before direct connection.\n");
						game::CL_VirtualLobbyShutdown(0, 0);
					}

					scheduler::once([target, mapname, gametype, max_clients, attempt]
					{
						if (!is_connection_attempt_current(*attempt))
						{
							return;
						}

						connect_to_server(target, mapname, gametype, max_clients, *attempt);
					}, scheduler::pipeline::main);
				}, scheduler::pipeline::main);
			};

			network::on("s2x_infoResponse", [handle_info_response](const game::netadr_s& from, const std::string_view& data)
			{
				if (data.size() <= 8192)
				{
					handle_info_response(from, utils::info_string{data});
				}
			});

			network::on("s2x_contentUrl", [handle_info_response](const game::netadr_s& from, const std::string_view& data)
			{
				if (!pending_download_info || !connect_state.query_pending || !is_matching_ip_endpoint(from, connect_state.host))
				{
					return;
				}

				const auto separator = data.find(' ');
				if (separator == std::string_view::npos || data.substr(0, separator) != connect_state.challenge)
				{
					return;
				}

				const auto location = data.substr(separator + 1);
				const auto split = location.find('\\');
				const auto base = location.substr(0, split);
				if (base.size() > utils::download::max_base_url_size || data.size() > network::routing::max_payload_size)
				{
					return;
				}

				const auto suffix = split == std::string_view::npos ? std::string_view{} : location.substr(split + 1);
				const auto fields = utils::string::split(std::string{suffix}, '\\');
				if (location.ends_with('\\') || fields.size() > 4 || fields.size() % 2 != 0
					|| !std::ranges::all_of(fields, content::valid_hash))
				{
					return;
				}

				auto info = std::move(*pending_download_info);
				for (std::size_t i = 0; i < fields.size(); i += 2)
				{
					// A rotation can change the map between the offer and this reply.
					for (const std::string key : { "content_mod", "content_map" })
					{
						if (info.get(key + "_hash") == fields[i])
						{
							info.set(key + "_paths", fields[i + 1]);
						}
					}
				}

				pending_download_info.reset();
				const auto url = utils::download::resolve_base_url(std::string{base});
				info.set("sv_wwwBaseUrl", url);
				if (url.empty())
				{
					info.set("content_download", "0");
				}

				handle_info_response(from, info);
			});
		}
	};
}

REGISTER_COMPONENT(party::component)
