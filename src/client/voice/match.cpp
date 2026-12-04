#include <std_include.hpp>

#include "match.hpp"

#include "component/dedicated_party.hpp"
#include "component/headquarters.hpp"
#include "component/party.hpp"
#include "component/scheduler.hpp"
#include "component/scripting.hpp"

#include <utils/hook.hpp>

#include <bit>
#include <charconv>
#include <mutex>

namespace voice::match
{
	namespace
	{
		struct player
		{
			std::uint64_t xuid{};
			int team{};
			bool alive{};
			std::uint8_t movement_type{};
			std::array<float, 3> origin{};
			std::optional<std::uint64_t> visible_to{};
		};

		struct match_state
		{
			unsigned int server_id{};
			std::array<player, 48> players{};
		};

		std::mutex state_mutex;
		match_state state;

		std::optional<std::uint64_t> visible_to(const game::mp::gentity_s& entity)
		{
			// SV_BuildEntityList (0x6EA480) and SV_WriteDeltaEntities (0x6F04A0).
			// Attached entities also depend on their parent in the observer's snapshot.
			if (!entity.linked || (entity.svFlags & 1))
			{
				return 0;
			}

			if (entity.linkInfo & 0x7FF)
			{
				return std::nullopt;
			}

			const auto hidden = entity.clientMask[0] | (static_cast<std::uint64_t>(entity.clientMask[1]) << 32);
			return ~hidden;
		}

		player read_player(const game::mp::client_t& slot)
		{
			if (slot.state != 5 || slot.testClient || !slot.gentity || !slot.gentity->client)
			{
				return {};
			}

			const auto end = std::find(std::begin(slot.guid), std::end(slot.guid), '\0');
			std::uint64_t xuid{};
			const auto parsed = std::from_chars(slot.guid, end, xuid, 16);
			if (end == std::end(slot.guid) || parsed.ec != std::errc{} || parsed.ptr != end)
			{
				return {};
			}

			const auto& client = *slot.gentity->client;
			const auto& ps = client.ps;

			// CL_ShouldSendPeerVoiceData (0x87D5B) tests both health and movement flags.
			const bool alive = ps.health != 0 && (ps.flags & 0xC000) == 0x8000;
			return {xuid, client.team, alive, ps.pm_type, std::to_array(ps.origin), visible_to(*slot.gentity)};
		}

		void capture_players()
		{
			if (!game::SV_Loaded())
			{
				return;
			}

			// Gameplay client pointers belong to the server thread. Publish only the
			// values the main thread needs to authorize the next voice packet.
			match_state next{*game::mp::sv_serverId};
			const auto* clients = *game::mp::svs_clients;
			const auto count = *game::sv_maxclients;
			if (clients && count > 0 && count <= static_cast<int>(next.players.size()))
			{
				for (int i = 0; i < count; ++i)
				{
					next.players[i] = read_player(clients[i]);
				}
			}

			std::lock_guard lock(state_mutex);
			state = next;
		}

		struct voice_range
		{
			float full_distance_sq;
			float end_distance_sq;
			float minimum_gain;

			bool allows(const player& speaker, const player& listener) const
			{
				const auto delta_x = speaker.origin[0] - listener.origin[0];
				const auto delta_y = speaker.origin[1] - listener.origin[1];
				const auto delta_z = speaker.origin[2] - listener.origin[2];
				const auto distance_sq = delta_x * delta_x + delta_y * delta_y + delta_z * delta_z;
				if (!(distance_sq < end_distance_sq))
				{
					return false;
				}

				if (distance_sq < full_distance_sq)
				{
					return 1.0f > minimum_gain;
				}

				const auto gain = 1.0 - (static_cast<double>(distance_sq) - full_distance_sq)
					/ (static_cast<double>(end_distance_sq) - full_distance_sq);
				return static_cast<float>(gain) > minimum_gain;
			}
		};

		voice_range get_voice_range()
		{
			// Registered together by the native voice code at 0x87980.
			const auto* full = *reinterpret_cast<game::dvar_t**>(0x14DB598_g);
			const auto* end = *reinterpret_cast<game::dvar_t**>(0x14DB590_g);
			const auto* minimum = *reinterpret_cast<game::dvar_t**>(0x14DB5A0_g);
			if (!full || !end || !minimum)
			{
				return {};
			}

			return {full->current.value, end->current.value, minimum->current.value};
		}

		bool shares_voice_channel(const player& speaker, const player& listener, const unsigned int talker)
		{
			// Native voice allows movement type 6 at 0x87DC3 and team zero is free-for-all.
			if (speaker.movement_type == 6)
			{
				return true;
			}

			if (speaker.team != listener.team)
			{
				return false;
			}

			if (speaker.team == 0)
			{
				return true;
			}

			// In team games native voice checks whether the listener's entity is
			// present in the speaker's snapshot. Only grant known visibility.
			if (speaker.alive != listener.alive || !listener.visible_to)
			{
				return false;
			}

			const bool visible_to_speaker = (*listener.visible_to & (1ULL << talker)) != 0;
			return speaker.alive == visible_to_speaker;
		}

		std::uint64_t channel_recipients(const game::SessionData* session, std::uint64_t requested)
		{
			if (!utils::hook::invoke<bool>(0x827210_g, session, 2))
			{
				return requested;
			}

			// The native channel check groups split-screen listeners by physical endpoint.
			std::uint64_t allowed{};
			while (requested)
			{
				const auto index = std::countr_zero(requested);
				requested &= requested - 1;

				if (utils::hook::invoke<int>(0x468930_g, session, index))
				{
					allowed |= 1ULL << index;
				}
			}

			return allowed;
		}

		std::uint64_t match_recipients(const match_state& snapshot, const unsigned int server_id,
			const game::SessionData& session, const unsigned int talker, std::uint64_t requested,
			const bool zombies, const voice_range* range)
		{
			const auto& speaker = snapshot.players[talker];
			if (!snapshot.server_id || snapshot.server_id != server_id
				|| !speaker.xuid || speaker.xuid != session.members[talker].xuid)
			{
				return 0;
			}

			std::uint64_t allowed{};
			while (requested)
			{
				const auto index = std::countr_zero(requested);
				requested &= requested - 1;

				const auto& member = session.members[index];
				const auto& listener = snapshot.players[index];
				if (!member.active || !listener.xuid || listener.xuid != member.xuid)
				{
					continue;
				}

				if ((zombies || shares_voice_channel(speaker, listener, talker)) && (!range || range->allows(speaker, listener)))
				{
					allowed |= 1ULL << index;
				}
			}

			return allowed;
		}
	}

	void initialize()
	{
		scheduler::loop(capture_players, scheduler::server);
		scripting::on_shutdown([](int)
		{
			std::lock_guard lock(state_mutex);
			state = {};
		});
	}

	std::uint64_t allowed_recipients(const game::PartyData* party, const unsigned int talker, std::uint64_t requested)
	{
		const auto* session = party->session;

		requested = channel_recipients(session, requested);

		const bool frontend = game::virtual_lobby_loaded();

		// A dedicated game lobby can use the full HQ map as its waiting room.
		const bool headquarters_map = frontend && !dedicated_party::is_active()
			&& party::loaded_map_name() == headquarters::map_name;
		if (frontend && !headquarters_map)
		{
			// Awake parties use lobby voice. A playable frontend with a sleeping
			// party takes the native gameplay branch (0x87B14).
			const bool lobby_voice = *game::frontend_state != 1 || utils::hook::invoke<int>(0x481690_g, party);
			return lobby_voice ? requested : 0;
		}

		const auto party_type = headquarters_map ? headquarters::party_type : 0;
		const bool serving = headquarters_map ? game::SV_Loaded() : game::is_server_running();
		if (!requested || !serving || party != game::Lobby_GetPartyData(party_type))
		{
			return 0;
		}

		// Native voice applies proximity before the Zombies exception (0x87BFB, 0x87DF5).
		const bool proximity = utils::hook::invoke<bool>(0x827850_g, session);
		const bool zombies = utils::hook::invoke<bool>(0xB8CB0_g);
		const auto range = proximity ? get_voice_range() : voice_range{};

		std::lock_guard lock(state_mutex);
		return match_recipients(state, *game::mp::sv_serverId, *session, talker, requested,
			zombies, proximity ? &range : nullptr);
	}
}
