#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "dedicated_party.hpp"
#include "arena.hpp"
#include "fastfiles.hpp"
#include "party_client.hpp"
#include "headquarters.hpp"
#include "network.hpp"
#include "party.hpp"
#include "command.hpp"
#include "scheduler.hpp"

#include "console/console.hpp"

#include "game/content.hpp"
#include "game/content_manifest.hpp"
#include "game/game.hpp"

#include <utils/finally.hpp>
#include <utils/flags.hpp>
#include <utils/hook.hpp>
#include <utils/nt.hpp>
#include <utils/string.hpp>

namespace dedicated_party
{
	namespace
	{
		constexpr std::uint32_t party_host_state_mask = 0xFC;
		constexpr auto party_member_limit = 48;
		constexpr auto private_party_creation_timeout = 90s;
		utils::hook::detour party_host_start_party_hook;

		enum class dedicated_party_stage
		{
			inactive,
			waiting_for_private_party,
			waiting_for_game_lobby,
			waiting_for_match_settings,
			waiting_for_intermission,
			waiting_for_countdown,
			match_running,
			ending_match,
			waiting_for_lobby,
		};

		struct dedicated_party_state_t
		{
			dedicated_party_stage stage{ dedicated_party_stage::inactive };
			std::vector<dedicated_match_t> rotation{};
			std::optional<dedicated_match_t> requested_next_match{};
			std::optional<dedicated_match_t> requested_rotation_match{};
			dedicated_match_t current_match{};
			std::uint64_t match_sequence{};
			std::size_t next_rotation_index{};
			int player_capacity{};
			game::PartyData* private_party{};
			game::PartyData* game_lobby{};
			std::chrono::steady_clock::time_point stage_started{};
			std::chrono::steady_clock::time_point last_launch_request{};
			bool reported_prematch_wait{};
		};

		dedicated_party_state_t dedicated_party_state{};
		game::dvar_t* party_match_start_delay{};
		game::dvar_t* sv_maxplayers{};
		game::dvar_t* sv_minplayers{};
		game::dvar_t* sv_maprotation{};
		game::dvar_t* sv_maprotation_current{};
		bool map_rotate_requested{};
		thread_local std::optional<game::PartyTeamGroups>* prematch_team_backup{};

		void set_stage(const dedicated_party_stage stage)
		{
			dedicated_party_state.stage = stage;
			dedicated_party_state.stage_started = std::chrono::steady_clock::now();
			dedicated_party_state.reported_prematch_wait = false;
			if (stage == dedicated_party_stage::waiting_for_countdown)
			{
				dedicated_party_state.last_launch_request = {};
			}
		}

		game::PartyData* get_private_party_data()
		{
			return game::Party_GetPrivatePartyData();
		}

		bool is_dedicated_game_lobby(game::PartyData* party_data)
		{
			return is_active() && party_data && party_data == game::Lobby_GetPartyData(0);
		}

		bool is_dedicated_game_session(game::SessionData* session)
		{
			return session && is_dedicated_game_lobby(
				utils::hook::invoke<game::PartyData*>(0x6FDE30_g, session));
		}

		char party_host_start_party_stub(game::PartyData* party_data,
			const unsigned int local_client_num, const unsigned int controller_index,
			const char flags, const int private_slots, int public_slots)
		{
			if (is_dedicated_game_lobby(party_data))
			{
				// These counts are also serialized in partystate. Keep the full index
				// range on both peers; admission and member allocation are bounded below.
				public_slots = get_session_capacity() - private_slots;
			}

			return party_host_start_party_hook.invoke<char>(party_data, local_client_num,
				controller_index, flags, private_slots, public_slots);
		}

		void party_host_initialize_stub(game::PartyData* party_data, const int controller_index)
		{
			if (is_dedicated_game_lobby(party_data))
			{
				// Set this before Session_StartHost registers the local member. Moving
				// only the gameplay scan would leave the owner's XUID in human slot 0.
				party_data->hostIndex = static_cast<std::uint8_t>(get_host_member_index());
			}

			utils::hook::invoke<void>(0x490E70_g, party_data, controller_index);
		}

		int party_join_capacity_stub(game::SessionData* session)
		{
			return is_dedicated_game_session(session)
				? get_member_capacity(dedicated_party_state.player_capacity)
				: utils::hook::invoke<int>(0x6FD030_g, session);
		}

		int party_member_allocation_limit_stub(game::SessionData* session)
		{
			// Free and expired reservations must always use playable indices. In
			// particular, do not fill the gap below the owner on a smaller server.
			return is_dedicated_game_session(session)
				? dedicated_party_state.player_capacity
				: utils::hook::invoke<int>(0x6FD030_g, session);
		}

		bool party_is_team_member_stub(game::PartyData* party_data, const int member_index)
		{
			// Keep the frontend owner registered for session/transport purposes, but
			// exclude it from the groups used for team balancing and atomic joins.
			// Otherwise the join check tries to divide 19 members into equal teams.
			if (is_dedicated_game_lobby(party_data) && game::Party_IsHost(party_data, member_index))
			{
				return false;
			}

			return utils::hook::invoke<bool>(0x481980_g, party_data, member_index);
		}

		int balance_match_teams_stub(game::PartyData* party_data, const int players, const int max_team_diff,
			const int seed)
		{
			const auto balance = [&]
			{
				return utils::hook::invoke<int>(0x72FCF0_g, party_data, players, max_team_diff, seed);
			};
			const auto result = balance();
			auto& teams = party_data->teamGroups;
			if (result || !prematch_team_backup || party_data != dedicated_party_state.game_lobby
				|| !std::ranges::any_of(std::span(teams.groups).first(teams.count), [](const auto& group)
				{
					return group.memberCount > 1;
				}))
			{
				return result;
			}

			// An entire friend party can be the only group in the lobby. If stock balancing
			// cannot keep the groups together, let it assign teams to individual players.
			const auto& original = prematch_team_backup->emplace(teams);
			teams = {};
			for (const auto& group : std::span(original.groups).first(original.count))
			{
				for (const auto member : std::span(group.members).first(group.memberCount))
				{
					auto& solo = teams.groups[teams.count++];
					solo.members[0] = member;
					solo.memberCount = 1;
					solo.skill = party_data->members[member].unrankedTeamSkill;
				}
			}

			const auto assigned = balance();
			if (assigned)
			{
				console::info("Dedicated party: assigned teams individually to start %s.\n",
					dedicated_party_state.current_match.map_name.data());
			}
			return assigned;
		}

		void prepare_match_teams(game::PartyData* party_data)
		{
			std::optional<game::PartyTeamGroups> backup;
			prematch_team_backup = &backup;
			const auto restore = utils::finally([&]
			{
				prematch_team_backup = nullptr;
				if (backup)
				{
					// PreMatch has applied the teams to the members. Keep their original party groups.
					party_data->teamGroups = *backup;
				}
			});
			game::PartyHost_PreMatch(party_data, 0);
		}

		int gscr_get_party_max_players_stub(game::PartyData* party_data)
		{
			return is_dedicated_game_lobby(party_data)
				? dedicated_party_state.player_capacity
				: utils::hook::invoke<int>(0x197110_g, party_data);
		}

		void sv_register_max_clients_stub(const int minimum)
		{
			utils::hook::invoke<void>(0x6DA7A0_g, minimum);

			if (is_active())
			{
				// SV_Startup will allocate using this player limit. Clear the modified flag
				// so the first round restart does not reload the map and reset the match.
				game::Dvar_SetIntByName("sv_maxclients", dedicated_party_state.player_capacity);

				if (auto* max_clients = game::Dvar_FindMalleableVar("sv_maxclients"))
				{
					game::Dvar_ClearModified(max_clients);
				}
			}
		}

		bool is_active_party_host(game::PartyData* party_data)
		{
			if (!party_data)
			{
				return false;
			}

			// These are the stock Party_IsRunning/host-readiness predicates used before
			// PartyHost_Frame is allowed to advance its prematch state machine.
			return game::Party_IsRunning(party_data) && game::Party_AreWeHost(party_data);
		}

		bool party_join_is_blocked_by_match_limit_stub(const void* join_restrictions, const int reason)
		{
			const auto blocked = utils::hook::invoke<bool>(0x2A6C20_g, join_restrictions, reason);
			auto* game_lobby = dedicated_party_state.game_lobby;

			// PartyHost's admission checks pass PartyData + 0x20 to the native
			// restriction reader: index 0 is the score limit, index 1 the time limit.
			// These flags are set while the match is still running, before endMatch.
			// Party_IsRunning is cleared during gameplay; the admission path already
			// checks that the party is active and we are its host.
			if (blocked && (reason == 0 || reason == 1)
				&& dedicated_party_state.stage != dedicated_party_stage::inactive
				&& game_lobby
				&& join_restrictions == reinterpret_cast<const std::byte*>(game_lobby) + 0x20
				&& game::Party_AreWeHost(game_lobby))
			{
				return false;
			}

			return blocked;
		}

		bool is_party_host_ready(game::PartyData* party_data)
		{
			return is_active_party_host(party_data) && !game::Party_IsWaitingForMembers(party_data);
		}

		void set_party_is_private_match(game::PartyData* party_data, const bool private_match)
		{
			if (!party_data)
			{
				return;
			}

			game::PartySettings_SetPrivateMatch(&party_data->settings, private_match);
			game::PartySettings_SetPublicMatch(&party_data->settings, !private_match);
		}

		void set_party_is_ranked_match(game::PartyData* party_data, const bool ranked)
		{
			if (!party_data)
			{
				return;
			}

			game::PartySettings_SetRankedMatch(&party_data->settings, ranked);
		}

		void configure_public_lobby()
		{
			if (game::environment::is_zombies())
			{
				return;
			}

			set_party_is_private_match(dedicated_party_state.game_lobby, false);
			set_party_is_ranked_match(dedicated_party_state.game_lobby, false);
		}

		void apply_configured_party_limits()
		{
			if (!sv_maxplayers || !sv_minplayers)
			{
				return;
			}

			const auto max_players = sv_maxplayers->current.integer;
			const auto min_players = std::min(sv_minplayers->current.integer, max_players);
			const auto member_capacity = get_member_capacity(max_players);
			dedicated_party_state.player_capacity = max_players;

			game::Dvar_SetIntByName("sv_maxclients", max_players);

			// The stock MP and Zombies private-party starters use this dvar to size
			// their hosted session, including the dedicated frontend owner.
			game::Dvar_SetIntByName("party_maxPrivatePartyPlayers", member_capacity);

			if (dedicated_party_state.private_party)
			{
				game::Party_SetMaxClients(dedicated_party_state.private_party, member_capacity);
			}

			if (dedicated_party_state.game_lobby)
			{
				game::Party_SetMaxClients(dedicated_party_state.game_lobby, member_capacity);
				game::Party_SetMinClients(dedicated_party_state.game_lobby, min_players);
			}
		}

		void set_game_is_private_match(const int local_client_num, const bool private_match)
		{
			auto* local_data = game::Lobby_GetLocalClientData(local_client_num);
			auto* party_data = game::Lobby_GetPartyDataFromLocalClient(local_data);
			set_party_is_private_match(party_data, private_match);
		}

		void set_game_is_ranked_match(const int local_client_num, const bool ranked)
		{
			auto* local_data = game::Lobby_GetLocalClientData(local_client_num);
			auto* party_data = game::Lobby_GetPartyDataFromLocalClient(local_data);
			set_party_is_ranked_match(party_data, ranked);
		}

		std::uint32_t xpartygo_private_match_stub(void*)
		{
			return 1;
		}

		void reset_party_launch_deadline()
		{
			if (!dedicated_party_state.game_lobby)
			{
				return;
			}

			// PartyHost_Frame only rebuilds its native countdown deadline when this
			// field is zero. The private postgame state reset leaves the old value intact.
			dedicated_party_state.game_lobby->launchDeadline = 0;
		}

		bool party_is_owned_by_local_client_zero(game::PartyData* party_data)
		{
			if (!party_data)
			{
				return false;
			}

			// Party_Frame reads the stored PartyActiveClient from this field for hosts.
			return party_data->activeClient.localClientNum == 0;
		}

		std::uint32_t get_party_host_state(game::PartyData* party_data)
		{
			return party_data->hostState & party_host_state_mask;
		}

		void reset_party_launch_state()
		{
			reset_party_launch_deadline();

			if (dedicated_party_state.game_lobby
				&& get_party_host_state(dedicated_party_state.game_lobby) != 4)
			{
				// PartyHost_Frame uses this native setter to return an interrupted launch
				// to prematch state 4 and broadcast the new state to party members.
				game::PartyHost_SetState(dedicated_party_state.game_lobby, 4);
			}
		}

		bool hosted_game_lobby_is_ready()
		{
			const auto game_lobby = dedicated_party_state.game_lobby;

			return game::virtual_lobby_loaded()
				&& game_lobby
				&& is_active_party_host(game_lobby)
				&& party_is_owned_by_local_client_zero(game_lobby)
				&& get_party_host_state(game_lobby) == 4;
		}

		int get_remote_party_member_count(game::PartyData* party_data)
		{
			if (!party_data)
			{
				return 0;
			}

			if (game::environment::is_zombies())
			{
				auto count = 0;
				for (auto index = 0; index < party_member_limit; ++index)
				{
					// Stock Party_IsMemberPresent is state >= 5. Do not advertise a
					// joining member until its partystate acknowledgement is committed.
					if (party_data->members[index].state >= 5
						&& !game::Party_IsHost(party_data, index)
						&& !game::Party_IsMemberLocalPlayer(party_data, index))
					{
						++count;
					}
				}

				return std::clamp(count, 0,
					game::environment::get_online_mode_info().max_players);
			}

			auto count = 0;
			for (auto index = 0; index < party_member_limit; ++index)
			{
				const auto state = party_data->members[index].state;
				if ((state & 0xFC) != 0 || state == 1)
				{
					++count;
				}
			}

			// The dedicated frontend owner is a real party member but not a player.
			return std::clamp(count - 1, 0,
				game::environment::get_online_mode_info().max_players);
		}

		bool has_pending_remote_party_member()
		{
			auto* party_data = dedicated_party_state.game_lobby;
			if (!party_data)
			{
				return false;
			}

			for (auto index = 0; index < party_member_limit; ++index)
			{
				const auto state = party_data->members[index].state;
				if (state >= 2 && state <= 4
					&& !game::Party_IsHost(party_data, index)
					&& !game::Party_IsMemberLocalPlayer(party_data, index))
				{
					return true;
				}
			}

			return false;
		}

		game::PartyData* get_hosted_game_lobby()
		{
			return dedicated_party_state.game_lobby
				? dedicated_party_state.game_lobby
				: game::Lobby_GetPartyData(0);
		}

		bool is_remote_lobby_member(game::PartyData* party_data, const int index)
		{
			return party_data->members[index].state >= 2
				&& !game::Party_IsHost(party_data, index)
				&& !game::Party_IsMemberLocalPlayer(party_data, index);
		}

		std::optional<lobby_status> make_lobby_status(game::PartyData* party_data,
			const std::string& map_name, const std::string& gametype)
		{
			if (!party_data)
			{
				return {};
			}

			lobby_status status{map_name, gametype};
			if (!party_data->session)
			{
				return status;
			}

			for (auto index = 0; index < party_member_limit; ++index)
			{
				if (!is_remote_lobby_member(party_data, index))
				{
					continue;
				}

				const auto& member = party_data->members[index];
				if (!member.xuid)
				{
					continue;
				}

				// The game matches party and session members by xuid.
				const auto& session_members = party_data->session->members;
				const auto session_member = std::ranges::find_if(session_members, [&](const game::SessionMember& candidate)
				{
					return candidate.active && candidate.xuid == member.xuid;
				});

				// Rcon tools need a real IP to use the xuid as guid; S2x stores raw peers as NA_IP or NA_BROADCAST.
				if (session_member == std::end(session_members)
					|| (session_member->address.type != game::NA_IP && session_member->address.type != game::NA_BROADCAST))
				{
					continue;
				}

				status.members.push_back({
					index,
					static_cast<int>(session_member - std::begin(session_members)),
					member.xuid,
					std::string{member.name, strnlen(member.name, sizeof(member.name))},
					network::net_adr_to_string(session_member->address),
					member.state < 5,
				});
			}

			return status;
		}

		game::PartyData* get_waiting_game_lobby()
		{
			if (!game::environment::is_dedicated() || !is_active() || game::is_server_running())
			{
				return nullptr;
			}

			return get_hosted_game_lobby();
		}

		std::string lobby_kick_reason{};

		void send_lobby_kick_stub(const game::netadr_s* to, const char* data, const int sock, void* relay)
		{
			// Stock clients match only the first token, so the quoted reason is ignored by them.
			if (lobby_kick_reason.empty())
			{
				utils::hook::invoke<void>(0x76E200_g, to, data, sock, relay);
				return;
			}

			const auto message = std::format("{} \"{}\"", data, lobby_kick_reason);
			utils::hook::invoke<void>(0x76E200_g, to, message.data(), sock, relay);
		}

		bool has_local_gameplay_client()
		{
			auto* clients = *game::mp::svs_clients;
			if (!clients)
			{
				return false;
			}

			for (auto i = 0; i < *game::sv_maxclients; ++i)
			{
				if (clients[i].state != 0 && clients[i].remoteAddress.type == game::NA_LOOPBACK)
				{
					return true;
				}
			}

			return false;
		}

		bool make_match(const std::string& map_name, const std::string& gametype,
			dedicated_match_t& match)
		{
			// Parsing a rotation must not displace the map in the live lobby.
			// Only stock maps have a permanent native entry.
			if (content::is_stock_map_zone(map_name))
			{
				int index = 0;
				if (!party::resolve_map_index(map_name, index))
				{
					return false;
				}
			}
			else if (!content::valid_map_for_mode(map_name, game::environment::get_online_mode_info().token)
				|| !arena::can_register_map(map_name))
			{
				return false;
			}

			if (!party::validate_gametype(gametype))
			{
				console::error("Gametype '%s' is not available locally.\n", gametype.data());
				return false;
			}

			match = { map_name, gametype };
			return true;
		}

		bool parse_multiplayer_map_rotation(const std::string& value, std::vector<dedicated_match_t>& rotation)
		{
			rotation.clear();
			std::istringstream stream{ value };
			std::string token{};
			auto gametype = utils::string::to_lower(party::loaded_gametype());
			bool gametype_needs_map = false;

			while (stream >> token)
			{
				const auto keyword = utils::string::to_lower(token);
				if (keyword == "gametype")
				{
					if (gametype_needs_map)
					{
						console::error(
							"Dedicated map rotation: gametype '%s' is not followed by a map.\n",
							gametype.data());
					}

					if (!(stream >> gametype))
					{
						console::error(
							"Dedicated map rotation: 'gametype' is missing its value.\n");
						break;
					}

					gametype = utils::string::to_lower(gametype);
					gametype_needs_map = true;
					continue;
				}

				if (keyword == "map")
				{
					std::string map_name{};
					if (!(stream >> map_name))
					{
						console::error("Dedicated map rotation: 'map' is missing its value.\n");
						break;
					}

					map_name = utils::string::to_lower(map_name);
					gametype_needs_map = false;

					dedicated_match_t match{};
					if (!make_match(map_name, gametype, match))
					{
						console::error(
							"Dedicated map rotation: skipping invalid entry '%s %s'.\n",
							map_name.data(), gametype.data());
						continue;
					}

					rotation.emplace_back(std::move(match));
					continue;
				}

				console::error(
					"Dedicated map rotation: unexpected token '%s'; expected 'gametype' or 'map'.\n",
					token.data());
			}

			if (gametype_needs_map)
			{
				console::error(
					"Dedicated map rotation: gametype '%s' is not followed by a map.\n",
					gametype.data());
			}

			if (rotation.empty())
			{
				console::error("Dedicated map rotation: no valid matches were found.\n");
				return false;
			}

			return true;
		}

		bool parse_zombies_map_rotation(const std::string& value, std::vector<dedicated_match_t>& rotation)
		{
			rotation.clear();
			std::istringstream stream{ value };
			std::string token{};
			const auto gametype = std::string{
				game::environment::get_online_mode_info().default_gametype };
			auto gametype_is_valid = true;

			while (stream >> token)
			{
				const auto keyword = utils::string::to_lower(token);
				if (keyword == "gametype")
				{
					std::string configured_gametype{};
					if (!(stream >> configured_gametype))
					{
						console::error(
							"Dedicated Zombies rotation: 'gametype' is missing its value.\n");
						break;
					}

					configured_gametype = utils::string::to_lower(configured_gametype);
					gametype_is_valid = configured_gametype == gametype;
					if (!gametype_is_valid)
					{
						console::error(
							"Dedicated Zombies rotation: gametype '%s' is invalid; "
							"only 'zombies' is supported.\n",
							configured_gametype.data());
					}

					continue;
				}

				if (keyword == "map")
				{
					std::string map_name{};
					if (!(stream >> map_name))
					{
						console::error(
							"Dedicated Zombies rotation: 'map' is missing its value.\n");
						break;
					}

					map_name = utils::string::to_lower(map_name);
					if (!gametype_is_valid)
					{
						console::error(
							"Dedicated Zombies rotation: skipping map '%s' after an "
							"invalid gametype.\n",
							map_name.data());
						gametype_is_valid = true;
						continue;
					}

					dedicated_match_t match{};
					if (!make_match(map_name, gametype, match))
					{
						console::error(
							"Dedicated Zombies rotation: skipping invalid map '%s'.\n",
							map_name.data());
						continue;
					}

					rotation.emplace_back(std::move(match));
					continue;
				}

				console::error(
					"Dedicated Zombies rotation: unexpected token '%s'; "
					"expected 'map' or optional 'gametype zombies'.\n",
					token.data());
			}

			if (rotation.empty())
			{
				console::error(
					"Dedicated Zombies rotation: no valid maps were found.\n");
				return false;
			}

			return true;
		}

		bool parse_map_rotation(const std::string& value, std::vector<dedicated_match_t>& rotation)
		{
			switch (game::environment::get_mode())
			{
			case game::environment::mode::multiplayer:
				return parse_multiplayer_map_rotation(value, rotation);

			case game::environment::mode::zombies:
				return parse_zombies_map_rotation(value, rotation);
			}

			return false;
		}

		bool parse_map_rotation(std::vector<dedicated_match_t>& rotation)
		{
			rotation.clear();
			if (!sv_maprotation || !sv_maprotation->current.string
				|| !sv_maprotation->current.string[0])
			{
				console::error("Dedicated map rotation: sv_maprotation is empty.\n");
				return false;
			}

			return parse_map_rotation(sv_maprotation->current.string, rotation);
		}

		std::string build_map_rotation(const std::vector<dedicated_match_t>& rotation, const std::size_t start)
		{
			std::string result{};

			for (auto i = start; i < rotation.size(); ++i)
			{
				if (!result.empty())
				{
					result.push_back(' ');
				}

				if (!game::environment::is_zombies())
				{
					result.append("gametype ");
					result.append(rotation[i].gametype);
					result.push_back(' ');
				}

				result.append("map ");
				result.append(rotation[i].map_name);
			}

			return result;
		}

		std::optional<dedicated_match_t> take_map_rotation_current()
		{
			if (!sv_maprotation_current || !sv_maprotation_current->current.string
				|| !sv_maprotation_current->current.string[0])
			{
				return {};
			}

			const std::string value = sv_maprotation_current->current.string;

			std::vector<dedicated_match_t> rotation{};
			const auto parsed = parse_map_rotation(value, rotation);

			const auto remaining = parsed ? build_map_rotation(rotation, 1) : std::string{};
			game::Dvar_SetString(sv_maprotation_current, remaining.data());

			if (!parsed || rotation.empty())
			{
				console::error("Dedicated map rotation: ignoring invalid sv_mapRotationCurrent '%s'.\n",
					value.data());
				return {};
			}

			console::info("Dedicated map rotation: next match from sv_mapRotationCurrent is %s %s.\n",
				rotation.front().map_name.data(), rotation.front().gametype.data());

			return rotation.front();
		}

		void handle_map_rotate()
		{
			if (!sv_maprotation)
			{
				map_rotate_requested = true;
				return;
			}

			if (!is_active())
			{
				std::vector<dedicated_match_t> rotation{};
				if (!parse_map_rotation(rotation) || !set_rotation(std::move(rotation)))
				{
					return;
				}

				map_rotate_requested = false;
				start();
				return;
			}

			if (!rotate())
			{
				console::error("Dedicated map rotation is not available.\n");
			}
		}

		void apply_match_start_delay()
		{
			if (!party_match_start_delay
				|| game::environment::is_zombies())
			{
				return;
			}

			// PartyHost_Frame adds the native pregame and game-start timers. Remove the
			// stock pregame delay so party_matchStartDelay remains the complete countdown.
			game::Dvar_SetIntByName("pt_pregameStartTimerLength", 0);
			game::Dvar_SetIntByName("pt_gameStartTimerLength",
				party_match_start_delay->current.integer);
		}

		void prepare_match_settings(const dedicated_match_t& match)
		{
			if (game::environment::is_zombies())
			{
				return;
			}

			if (!party::set_match_rules_gametype(match.gametype))
			{
				console::error("Dedicated party: failed to select match-rules gametype '%s'.\n",
					match.gametype.data());
			}
		}

		void prepare_postmatch_lobby()
		{
			fastfiles::set_loading_map({});
			apply_match_start_delay();
			configure_public_lobby();
			apply_configured_party_limits();
			reset_party_launch_state();
		}

		void fail_lifecycle(const char* message)
		{
			console::error("Dedicated party: %s\n", message);
			utils::nt::terminate(1);
		}

		void apply_dedicated_match_settings(const dedicated_match_t& match)
		{
			// The MP list is sorted again when the native usermap changes.
			// Resolve by name at use time, including the final launch settings.
			int index = 0;
			if (!party::resolve_map_index(match.map_name, index))
			{
				fail_lifecycle("could not register the selected rotation map.");
				return;
			}

			party::apply_map_settings(match.map_name, match.gametype, index);

			if (game::environment::is_zombies())
			{
				return;
			}

			// PartyHost_StartMatch sends the hosted party fields in its go message, but
			// initializes g_gametype from the launch state selected by sub_470D30(1).
			// UI_SetMap may target a different state while the public lobby is active.
			auto* launch_state = game::Lobby_GetPartyDataFromLocalClient(
				game::Lobby_GetLocalClientData(1));
			if (launch_state)
			{
				game::Party_SetMapName(launch_state, match.map_name.data());
				game::Party_SetGameType(launch_state, match.gametype.data());
			}
		}

		void apply_match(const dedicated_match_t& match)
		{
			apply_match_start_delay();
			reset_party_launch_state();

			configure_public_lobby();
			prepare_match_settings(match);

			dedicated_party_state.current_match = match;
			++dedicated_party_state.match_sequence;

			console::info("Dedicated party: selected next map %s %s.\n",
				match.map_name.data(), match.gametype.data());
			set_stage(dedicated_party_stage::waiting_for_match_settings);
		}

		std::int64_t party_host_auto_start_stub(game::PartyData* party_data, void* active_client)
		{
			if (party_data == dedicated_party_state.game_lobby)
			{
				if (dedicated_party_state.stage != dedicated_party_stage::waiting_for_countdown)
				{
					return 0;
				}

			}

			return game::PartyHost_AutoStart(party_data, active_client);
		}

		void party_host_start_match_stub(game::PartyData* party_data, void* active_client)
		{
			if (party_data == dedicated_party_state.game_lobby
				&& dedicated_party_state.stage == dedicated_party_stage::waiting_for_countdown)
			{
				auto* launch_state = game::Lobby_GetPartyDataFromLocalClient(
					game::Lobby_GetLocalClientData(1));
				const auto* party_gametype = game::Party_GetGameType(party_data);
				const auto* launch_gametype = launch_state
					? game::Party_GetGameType(launch_state)
					: "";
				const std::string_view party_gametype_value = party_gametype ? party_gametype : "";
				const std::string_view launch_gametype_value = launch_gametype ? launch_gametype : "";
				if (dedicated_party_state.current_match.gametype != party_gametype_value
					|| dedicated_party_state.current_match.gametype != launch_gametype_value)
				{
					console::info(
						"Dedicated party: correcting launch gametype party='%s' state='%s' to '%s'.\n",
						party_gametype ? party_gametype : "",
						launch_gametype ? launch_gametype : "",
						dedicated_party_state.current_match.gametype.data());
				}

				// PartyHost_StartMatch reads these fields for the final go message and
				// server preload. Public auto-start may have selected a playlist entry.
				apply_dedicated_match_settings(dedicated_party_state.current_match);
				apply_configured_party_limits();
			}

			game::PartyHost_StartMatch(party_data, active_client);
		}

		bool stage_timed_out(const std::chrono::seconds timeout)
		{
			return std::chrono::steady_clock::now() - dedicated_party_state.stage_started >= timeout;
		}

		void request_native_match_start()
		{
			if (game::environment::is_zombies()
				&& has_pending_remote_party_member())
			{
				return;
			}

			const auto now = std::chrono::steady_clock::now();
			if (dedicated_party_state.last_launch_request.time_since_epoch().count() != 0
				&& now - dedicated_party_state.last_launch_request < 1s)
			{
				return;
			}

			dedicated_party_state.last_launch_request = now;
			game::Cbuf_AddText(0, "xpartygo\n");
		}

		dedicated_match_t take_rotation_match()
		{
			const auto index = dedicated_party_state.next_rotation_index;
			dedicated_party_state.next_rotation_index =
				(index + 1) % dedicated_party_state.rotation.size();
			return dedicated_party_state.rotation[index];
		}

		dedicated_match_t take_next_candidate()
		{
			if (dedicated_party_state.requested_next_match.has_value())
			{
				auto match = std::move(*dedicated_party_state.requested_next_match);
				dedicated_party_state.requested_next_match.reset();
				return match;
			}

			if (auto match = take_map_rotation_current())
			{
				return std::move(*match);
			}

			if (dedicated_party_state.requested_rotation_match.has_value())
			{
				auto match = std::move(*dedicated_party_state.requested_rotation_match);
				dedicated_party_state.requested_rotation_match.reset();
				return match;
			}

			return take_rotation_match();
		}

		dedicated_match_t take_next_match()
		{
			// A map can disappear between parsing the rotation and match end.
			// Try each configured replacement at most once.
			auto next = take_next_candidate();
			for (auto remaining = dedicated_party_state.rotation.size(); remaining > 0; --remaining)
			{
				if (content::is_stock_map_zone(next.map_name) || arena::can_register_map(next.map_name))
				{
					break;
				}

				console::warn("Dedicated party: skipping unavailable map '%s'.\n", next.map_name.data());
				next = take_rotation_match();
			}

			return next;
		}

		bool run_lifecycle()
		{
			switch (dedicated_party_state.stage)
			{
			case dedicated_party_stage::waiting_for_private_party:
			{
				auto* private_party = get_private_party_data();
				if (game::CL_IsLocalClientInGame(0)
					&& is_party_host_ready(private_party)
					&& party_is_owned_by_local_client_zero(private_party))
				{
					dedicated_party_state.private_party = private_party;
					apply_configured_party_limits();
					console::info("Dedicated party: private party created.\n");

					apply_match_start_delay();
					// The stock command creates the hosted game-lobby object as a private
					// match. MP exposes it through its existing public-lobby policy after
					// creation; Zombies retains the native private-party flow.
					set_game_is_private_match(0, true);
					set_game_is_ranked_match(0, false);

					set_stage(dedicated_party_stage::waiting_for_game_lobby);

					// Run the host-creation command after this PartyHost frame returns. The
					// active-client gate above ensures the virtual-lobby handshake is complete.
					game::Cbuf_AddText(0, "xstartprivatematch\n");
				}
				else if (stage_timed_out(private_party_creation_timeout))
				{
					fail_lifecycle("online private-party creation timed out.");
					return scheduler::cond_end;
				}
				break;
			}

			case dedicated_party_stage::waiting_for_game_lobby:
			{
				auto* game_lobby = game::Lobby_GetPartyData(0);
				// PartyHost_StartParty installs the host and enters prematch state 4
				// synchronously. Party_IsWaitingForMembers remains true here because the
				// dedicated frontend owner intentionally has no gameplay party member.
				if (is_active_party_host(game_lobby)
					&& party_is_owned_by_local_client_zero(game_lobby)
					&& get_party_host_state(game_lobby) == 4)
				{
					dedicated_party_state.game_lobby = game_lobby;
					apply_configured_party_limits();
					party_client::refresh_presentation();

					// Stock StartPrivateMatch notifies the persistent private party only after
					// the hosted game lobby has completed creation.
					game::PartyHost_NotifyPrivateMatchCreated();
					console::info("Dedicated party: game lobby created.\n");
					apply_match(take_next_match());
				}
				else if (stage_timed_out(30s))
				{
					fail_lifecycle("private-match lobby creation timed out.");
					return scheduler::cond_end;
				}
				break;
			}

			case dedicated_party_stage::waiting_for_match_settings:
			{
				// MP's default_xboxlive.cfg executes in the stock main frame before this
				// pipeline. The common application below also publishes native Zombies
				// map state without running MP match-rule or team setup.
				apply_dedicated_match_settings(dedicated_party_state.current_match);
				apply_configured_party_limits();
				game::Cbuf_AddText(0, "xupdatepartystate\n");
				console::info("Dedicated party: countdown started.\n");
				set_stage(dedicated_party_stage::waiting_for_intermission);
				break;
			}

			case dedicated_party_stage::waiting_for_intermission:
			{
				if (stage_timed_out(std::chrono::seconds{
					party_match_start_delay->current.integer }))
				{
					if (game::environment::is_zombies())
					{
						if (get_party_host_state(dedicated_party_state.game_lobby) != 4)
						{
							break;
						}

						// Zombies owns its prematch work in PartyHost_Frame. Enter the
						// launch stage and use the stock lobby action without running the
						// Multiplayer team/setup branch or waiting for MP state 32.
						set_stage(dedicated_party_stage::waiting_for_countdown);
						request_native_match_start();
						break;
					}

					const auto host_state = get_party_host_state(dedicated_party_state.game_lobby);
					// Stock public matches prepare their teams before the final start request.
					// The dedicated xpartygo shim otherwise takes the private-match shortcut
					// and leaves Raid party members without an assigned team.
					if (host_state == 4)
					{
						prepare_match_teams(dedicated_party_state.game_lobby);
						apply_configured_party_limits();
					}

					const auto prematch_state = get_party_host_state(dedicated_party_state.game_lobby);
					if (prematch_state != 32)
					{
						if (!dedicated_party_state.reported_prematch_wait)
						{
							console::info("Dedicated party: waiting to start %s (host state %u, %d remote members).\n",
								dedicated_party_state.current_match.map_name.data(), prematch_state,
								get_remote_party_member_count(dedicated_party_state.game_lobby));
							dedicated_party_state.reported_prematch_wait = true;
						}
						break;
					}

					set_stage(dedicated_party_stage::waiting_for_countdown);

					// This is the stock outer action used by the lobby Start button. The
					// dedicated command shims only relax its private-match eligibility checks.
					game::Cbuf_AddText(0, "xpartygo\n");
				}
				break;
			}

			case dedicated_party_stage::waiting_for_countdown:
			{
				if (game::environment::is_zombies()
					&& game::virtual_lobby_loaded()
					&& !party::server_running()
					&& !game::SV_Loaded()
					&& get_party_host_state(dedicated_party_state.game_lobby) == 4)
				{
					// Native Zombies go has additional transient readiness gates. Retry
					// the stock action until its state/preload transition is observable.
					request_native_match_start();
				}

				if (party::server_running() && game::SV_Loaded()
					&& !game::virtual_lobby_loaded()
					&& party::loaded_map_name() == dedicated_party_state.current_match.map_name
					&& party::loaded_gametype() == dedicated_party_state.current_match.gametype)
				{
					if (has_local_gameplay_client())
					{
						console::error("Dedicated party: local client 0 occupied a gameplay slot.\n");
					}

					console::info("Dedicated party: match started.\n");
					set_stage(dedicated_party_stage::match_running);
				}
				else if (stage_timed_out(60s))
				{
					const auto& match = dedicated_party_state.current_match;
					fail_lifecycle(utils::string::va(
						"native match start timed out. Expected map='%s' gametype='%s', "
						"mapname='%s' g_gametype='%s', sv_running=%d SV_Loaded=%d virtual_lobby=%d.",
						match.map_name.data(), match.gametype.data(), party::loaded_map_name().data(),
						party::loaded_gametype().data(), party::server_running(), game::SV_Loaded(),
						game::virtual_lobby_loaded()));
					return scheduler::cond_end;
				}
				break;
			}

			case dedicated_party_stage::match_running:
				if (!party::server_running() && !game::SV_Loaded())
				{
					prepare_postmatch_lobby();
					console::info("Dedicated party: match ended.\n");
					set_stage(dedicated_party_stage::waiting_for_lobby);
				}
				break;

			case dedicated_party_stage::ending_match:
				if (!party::server_running() && !game::SV_Loaded())
				{
					prepare_postmatch_lobby();
					console::info("Dedicated party: match ended.\n");
					set_stage(dedicated_party_stage::waiting_for_lobby);
				}
				else if (stage_timed_out(30s))
				{
					fail_lifecycle("normal match end timed out.");
					return scheduler::cond_end;
				}
				break;

			case dedicated_party_stage::waiting_for_lobby:
				if (!party::server_running() && !game::SV_Loaded()
					&& hosted_game_lobby_is_ready())
				{
					console::info("Dedicated party: returned to lobby.\n");
					apply_match(take_next_match());
				}
				else if (stage_timed_out(30s))
				{
					fail_lifecycle("the persistent lobby did not recover after match end.");
					return scheduler::cond_end;
				}
				break;

			case dedicated_party_stage::inactive:
				return scheduler::cond_end;
			}

			return scheduler::cond_continue;
		}

		void end_match()
		{
			if (!game::environment::is_dedicated()
				|| dedicated_party_state.stage != dedicated_party_stage::match_running
				|| !party::server_running())
			{
				console::error("Dedicated party: no match is currently running.\n");
				return;
			}

			// This is S2's normal match-end entry. It records party results and sets the
			// stock end flag/reason consumed by SV_Frame; it does not shut the server down here.
			game::PartyHost_EndMatch();
			set_stage(dedicated_party_stage::ending_match);
		}
	}

	int get_host_member_index()
	{
		return game::environment::get_online_mode_info().max_players;
	}

	int get_session_capacity()
	{
		return get_member_capacity(get_host_member_index());
	}

	int get_max_players()
	{
		return is_active() ? dedicated_party_state.player_capacity : -1;
	}

	void start()
	{
		if (!game::environment::is_dedicated() || headquarters::is_host() || is_active()
			|| !game::virtual_lobby_loaded())
		{
			return;
		}

		if (dedicated_party_state.rotation.empty() && map_rotate_requested)
		{
			std::vector<dedicated_match_t> rotation{};
			if (!parse_map_rotation(rotation) || !set_rotation(std::move(rotation)))
			{
				if (!dedicated_party_state.requested_next_match.has_value())
				{
					return;
				}
			}

			map_rotate_requested = false;
		}

		if (dedicated_party_state.rotation.empty()
			&& dedicated_party_state.requested_next_match.has_value())
		{
			// A standalone map command seeds a repeatable one-entry lifecycle. When
			// a configured rotation exists, requested_next_match remains a one-match
			// override and rotation resumes afterward.
			dedicated_party_state.rotation.emplace_back(
				*dedicated_party_state.requested_next_match);
			console::info(
				"Dedicated party: using the map override as a one-entry rotation.\n");
		}

		if (dedicated_party_state.rotation.empty())
		{
			return;
		}

		auto rotation = std::move(dedicated_party_state.rotation);
		auto requested_next_match = std::move(
			dedicated_party_state.requested_next_match);
		dedicated_party_state = {};
		dedicated_party_state.rotation = std::move(rotation);
		dedicated_party_state.requested_next_match =
			std::move(requested_next_match);

		apply_configured_party_limits();
		apply_match_start_delay();
		set_stage(dedicated_party_stage::waiting_for_private_party);
		scheduler::schedule(run_lifecycle, scheduler::pipeline::main);

		auto* private_party = get_private_party_data();
		if (!is_party_host_ready(private_party) || !party_is_owned_by_local_client_zero(private_party))
		{
			game::Cbuf_AddText(0, "xstartprivateparty\n");
			console::info("Waiting for the online private party to initialize...\n");
		}
	}

	bool is_active()
	{
		return dedicated_party_state.stage != dedicated_party_stage::inactive;
	}

	std::optional<lobby_status> get_lobby_status()
	{
		const auto& match = dedicated_party_state.current_match;
		return make_lobby_status(get_waiting_game_lobby(), match.map_name, match.gametype);
	}

	std::optional<lobby_status> get_hq_status()
	{
		party::session::connect_info info{};
		if (!headquarters::get_connect_info(info))
		{
			return {};
		}

		auto* party_data = game::Lobby_GetPartyData(headquarters::party_type);
		return make_lobby_status(party_data, info.map_name, info.gametype);
	}

	bool kick_lobby_member(const int index, const std::string& reason)
	{
		auto* party_data = get_waiting_game_lobby();
		if (!party_data || index < 0 || index >= party_member_limit || !is_remote_lobby_member(party_data, index))
		{
			return false;
		}

		lobby_kick_reason = reason;
		game::PartyHost_KickMember(party_data, static_cast<std::uint8_t>(index), 1, "EXE_PLAYERKICKED");
		lobby_kick_reason.clear();
		return true;
	}

	std::string get_current_gametype()
	{
		if (!is_active())
		{
			return {};
		}

		return dedicated_party_state.current_match.gametype;
	}

	bool set_rotation(std::vector<dedicated_match_t> rotation)
	{
		if (headquarters::is_host() || is_active() || rotation.empty())
		{
			return false;
		}

		dedicated_party_state.rotation = std::move(rotation);
		dedicated_party_state.next_rotation_index = 0;
		dedicated_party_state.requested_rotation_match.reset();

		console::info("Dedicated map rotation:\n");
		for (std::size_t i = 0; i < dedicated_party_state.rotation.size(); ++i)
		{
			const auto& match = dedicated_party_state.rotation[i];
			console::info("%zu. %s %s\n", i + 1,
				match.map_name.data(), match.gametype.data());
		}

		return true;
	}

	bool rotate()
	{
		if (!is_active() || dedicated_party_state.rotation.empty())
		{
			return false;
		}

		dedicated_party_state.requested_rotation_match = take_rotation_match();
		if (!party::server_running()
			&& (dedicated_party_state.stage == dedicated_party_stage::waiting_for_match_settings
				|| dedicated_party_state.stage == dedicated_party_stage::waiting_for_intermission))
		{
			apply_match(take_next_match());
			return true;
		}

		const auto& match = *dedicated_party_state.requested_rotation_match;
		console::info("Next dedicated rotation match set to %s %s.\n",
			match.map_name.data(), match.gametype.data());
		return true;
	}

	bool set_next_match(const std::string& map_name, const std::string& gametype)
	{
		if (!game::environment::is_dedicated() || headquarters::is_host())
		{
			return false;
		}

		dedicated_party_state.requested_next_match = dedicated_match_t{ map_name, gametype };
		console::info("%s dedicated match set to %s %s.\n",
			is_active() ? "Next" : "Initial",
			map_name.data(), gametype.data());
		return true;
	}

	bool get_connect_info(party::session::connect_info& info)
	{
		if (!game::environment::is_dedicated() || !is_active())
		{
			return false;
		}

		auto* game_lobby = game::Lobby_GetPartyData(0);
		if (!game_lobby)
		{
			return false;
		}

		auto* session = game::Session_GetData(0);
		if (!session)
		{
			return false;
		}

		if (dedicated_party_state.current_match.map_name.empty()
			|| dedicated_party_state.current_match.gametype.empty())
		{
			return false;
		}

		info.session = party::session::describe(*session);
		info.map_name = dedicated_party_state.current_match.map_name;
		info.gametype = dedicated_party_state.current_match.gametype;
		info.match_sequence = dedicated_party_state.match_sequence;
		auto* hosted_game_lobby = dedicated_party_state.game_lobby
			? dedicated_party_state.game_lobby
			: game_lobby;
		info.player_count = get_remote_party_member_count(hosted_game_lobby);
		info.max_players = dedicated_party_state.player_capacity;
		info.match_running = game::is_server_running();

		return party::session::valid_descriptor(info.session)
			&& !info.map_name.empty()
			&& !info.gametype.empty();
	}

	class component final : public multiplayer_component
	{
	public:
		void post_unpack() override
		{
			if (!game::environment::is_dedicated() || headquarters::is_host())
			{
				return;
			}

			const auto& mode = game::environment::get_online_mode_info();
			sv_maxplayers = game::Dvar_RegisterInt(
				"sv_maxplayers", mode.max_players, 1,
				mode.max_players, game::DVAR_FLAG_NONE);
			sv_minplayers = game::Dvar_RegisterInt(
				"sv_minplayers", 1, 1,
				mode.max_players, game::DVAR_FLAG_NONE);
			party_match_start_delay = game::Dvar_RegisterInt(
				"party_matchStartDelay", 60, 0, 120, game::DVAR_FLAG_NONE);
			map_rotate_requested = utils::flags::has_flag("+map_rotate");

			party_host_start_party_hook.create(0x491DE0_g, party_host_start_party_stub);
			utils::hook::call(0x4924A9_g, party_host_initialize_stub);
			utils::hook::call(0x48CF62_g, send_lobby_kick_stub);

			// Native counts include the owner. Check the configured human limit plus
			// that member for join probes, individual joins, and atomic party joins.
			utils::hook::call(0x486A62_g, party_join_capacity_stub);
			utils::hook::call(0x487037_g, party_join_capacity_stub);
			utils::hook::call(0x488AFA_g, party_join_capacity_stub);

			// PartyHost's group builder seeds the host group, then appends present
			// members. Filter both sites so there is no empty host group either.
			// Admission still pads by session capacity minus the native member count;
			// both include the owner, so that padding already counts only vacant slots.
			utils::hook::call(0x4939F8_g, party_is_team_member_stub);
			utils::hook::call(0x493A27_g, party_is_team_member_stub);

			utils::hook::call(0x48AB77_g, party_member_allocation_limit_stub);
			utils::hook::call(0x48AC47_g, party_member_allocation_limit_stub);

			// Scripts use this value for gameplay (including bot population), where
			// the dedicated owner must never count as an additional player slot.
			utils::hook::call(0x5795DB_g, gscr_get_party_max_players_stub);
			utils::hook::call(0x6DCDE4_g, sv_register_max_clients_stub);

			// Only relax the score/time-limit checks for our persistent hosted lobby.
			// Stock emits pa_joinfailed 46/47 here (XBOXLIVE_CANTJOINSESSION_GAMELIMIT).
			// Capacity, migration and paused-game checks remain native; party.cpp
			// separately bypasses the Zombies-wave restriction for all hosts.
			utils::hook::call(0x486A7F_g, party_join_is_blocked_by_match_limit_stub);
			utils::hook::call(0x486A9C_g, party_join_is_blocked_by_match_limit_stub);

			scheduler::once([]
			{
				sv_maprotation = game::Dvar_RegisterString(
					"sv_maprotation", "", game::DVAR_FLAG_NONE);
				sv_maprotation_current = game::Dvar_RegisterString(
					"sv_mapRotationCurrent", "", game::DVAR_FLAG_NONE);
			}, scheduler::pipeline::main);

			if (game::environment::is_multiplayer())
			{
				// PartyHost's prematch team assignment consumes the groups immediately after this call.
				utils::hook::call(0x48D043_g, balance_match_teams_stub);

				// CL_Live_PartyGo checks the private-match flag three times: before
				// leaving the virtual lobby, as the fallback when the normal local host
				// check fails, and before requesting the match. Only MP stores its
				// dedicated game lobby as public.
				utils::hook::call(0x7F18C_g, xpartygo_private_match_stub);
				utils::hook::call(0x7F1B7_g, xpartygo_private_match_stub);
				utils::hook::call(0x7F1C3_g, xpartygo_private_match_stub);

				// This is the final PartyHost_StartMatch call after public playlist
				// setup. Reapply the MP rotation settings before it broadcasts go.
				utils::hook::call(0x48B214_g, party_host_start_match_stub);
			}

			// PartyHost_Frame has separate public/private auto-start sites. Both stay
			// gated until our dedicated intermission has elapsed.
			utils::hook::call(0x48B605_g, party_host_auto_start_stub);
			utils::hook::call(0x48B768_g, party_host_auto_start_stub);

			command::add("endMatch", [](const command::params&)
			{
				end_match();
			});

			command::add("map_rotate", handle_map_rotate);
		}
	};
}

REGISTER_COMPONENT(dedicated_party::component)
