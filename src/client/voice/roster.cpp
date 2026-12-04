#include <std_include.hpp>

#include "roster.hpp"
#include "peers.hpp"
#include "roster_protocol.hpp"

#include "component/network.hpp"
#include "component/scheduler.hpp"

#include <utils/cryptography.hpp>
#include <utils/hook.hpp>

namespace voice::roster
{
	namespace
	{
		struct roster_query
		{
			roster::request request{};
			std::uint64_t host_xuid{};
			game::netadr_s host{};
			std::chrono::steady_clock::time_point expires{};
		};

		const game::dvar_t* sv_voice{};
		std::array<roster_query, 3> roster_queries{};
		std::array<permission, 3> roster_permissions{};
		std::array<reply_limiter, 3> roster_reply_limits{};

		std::uint64_t host_xuid(const game::PartyData* party)
		{
			const auto host = party->hostIndex;
			if (host >= 48 || !party->session->members[host].active)
			{
				return 0;
			}

			return party->session->members[host].xuid;
		}

		void send_roster(const game::netadr_s& from, const std::string_view& data)
		{
			request query{};
			if (!network::is_raw_address(&from) || !read_request(data, query))
			{
				return;
			}

			auto* party = game::Lobby_GetPartyData(static_cast<int>(query.party));
			auto* session = party ? party->session : nullptr;
			if (!peers::is_active_session(session) || session->sessionId != query.session
				|| !game::Party_AreWeHost(party))
			{
				return;
			}

			const bool known_requester = std::ranges::any_of(session->members,
				[&](const game::SessionMember& member)
				{
					return member.active && member.xuid == query.requester && peers::same_peer(member.address, from);
				});

			if (!known_requester
				|| !roster_reply_limits[query.party].allow(from.addr, from.port, std::chrono::steady_clock::now()))
			{
				return;
			}

			policy response{sv_voice->current.enabled, std::nullopt};
			for (auto i = 0u; response.enabled && i < 48; ++i)
			{
				const auto& member = session->members[i];
				if (i != party->hostIndex && member.active && member.address.type == game::NA_LOOPBACK
					&& peers::is_local_user(member.xuid))
				{
					response.guest = host_member{
						i, static_cast<unsigned int>(member.address.localNetID), member.xuid
					};
					break;
				}
			}

			network::send(from, "s2x_voiceRosterResponse", write_response(query, response));
		}

		void receive_roster(const game::netadr_s& from, const std::string_view& data)
		{
			request echo{};
			policy response{};
			if (!network::is_raw_address(&from) || !read_response(data, echo, response))
			{
				return;
			}

			auto& query = roster_queries[echo.party];
			auto* party = game::Lobby_GetPartyData(static_cast<int>(echo.party));
			auto* session = party ? party->session : nullptr;
			if (!peers::is_active_session(session) || game::Party_AreWeHost(party) || session->sessionId != echo.session)
			{
				return;
			}

			const auto current_host = host_xuid(party);
			if (query.request != echo || query.host_xuid != current_host
				|| !peers::is_local_user(echo.requester) || !peers::same_peer(query.host, from)
				|| !peers::same_peer(party->hostAddress, from)
				|| std::chrono::steady_clock::now() >= query.expires)
			{
				return;
			}

			roster_permissions[echo.party] = {echo.session, query.host_xuid, from.addr, from.port,
				response.enabled, std::chrono::steady_clock::now() + 6s};
			query = {};

			if (!response.enabled || peers::is_local_user(current_host))
			{
				return;
			}

			// The native sender addresses the primary host by slot. Both its identity
			// and endpoint were checked against the outstanding query above.
			utils::hook::invoke<bool>(0x700680_g, session, party->hostIndex, &party->hostAddress);

			if (!response.guest)
			{
				return;
			}

			const auto& guest = *response.guest;
			const auto& member = session->members[guest.index];
			if (guest.index == party->hostIndex || !member.active || member.xuid != guest.xuid
				|| peers::is_local_user(guest.xuid))
			{
				return;
			}

			auto address = from;
			address.localNetID = static_cast<game::netsrc_t>(guest.local_net_id);
			utils::hook::invoke<bool>(0x700680_g, session, static_cast<unsigned char>(guest.index), &address);
		}

		void request_rosters()
		{
			for (auto i = 0u; i < roster_queries.size(); ++i)
			{
				auto& query = roster_queries[i];
				query = {};

				auto* party = game::Lobby_GetPartyData(static_cast<int>(i));
				auto* session = party ? party->session : nullptr;

				if (!peers::is_active_session(session) || game::Party_AreWeHost(party)
					|| !host_xuid(party) || !network::is_raw_address(&party->hostAddress))
				{
					continue;
				}

				const auto local = std::ranges::find_if(session->members,
					[](const game::SessionMember& member)
					{
						return member.active && peers::is_local_user(member.xuid);
					});

				if (local == std::end(session->members))
				{
					continue;
				}

				query.request = {i, session->sessionId, 0, local->xuid};
				do
				{
					utils::cryptography::random::get_data(&query.request.challenge, sizeof(query.request.challenge));
				} while (!query.request.challenge);

				query.host_xuid = host_xuid(party);
				query.host = party->hostAddress;
				query.expires = std::chrono::steady_clock::now() + 2s;

				network::send(query.host, "s2x_voiceRoster", write_request(query.request));
			}
		}
	}

	bool allows_voice(game::PartyData* party)
	{
		if (!party || !party->session || !party->session->active)
		{
			return false;
		}

		if (game::Party_AreWeHost(party))
		{
			return sv_voice && sv_voice->current.enabled;
		}

		if (!network::is_raw_address(&party->hostAddress))
		{
			return true;
		}

		for (auto i = 0u; i < roster_permissions.size(); ++i)
		{
			if (game::Lobby_GetPartyData(static_cast<int>(i)) == party)
			{
				return roster_permissions[i].allows(party->session->sessionId, host_xuid(party),
					party->hostAddress.addr, party->hostAddress.port, std::chrono::steady_clock::now());
			}
		}

		return false;
	}

	void reset_client_state()
	{
		roster_queries = {};
		roster_permissions = {};
	}

	void initialize()
	{
		sv_voice = game::Dvar_RegisterBool("sv_voice", true, game::DVAR_FLAG_SAVED);
		network::on("s2x_voiceRoster", send_roster);
		network::on("s2x_voiceRosterResponse", receive_roster);

		if (!game::environment::is_dedicated())
		{
			scheduler::loop(request_rosters, scheduler::main, 2s);
		}
	}
}
