#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "voice.hpp"
#include "network.hpp"
#include "scheduler.hpp"

#include "game/voice_packets.hpp"
#include "game/voice_roster.hpp"

#include <utils/cryptography.hpp>
#include <utils/hook.hpp>

#include <bit>
#include <mutex>

namespace voice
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

		enum class voice_origin
		{
			microphone,
			relay
		};

		struct receiver_key
		{
			std::uint32_t handle;
			std::uint32_t ip{};
			std::uint16_t port{};

			bool operator==(const receiver_key&) const = default;
		};

		struct receiver_budget
		{
			std::chrono::steady_clock::time_point expires{};
			receiver_key peer{};
			std::uint32_t microphone_bytes{};
			std::uint32_t relay_bytes{};
			std::array<std::uint8_t, 48> packets{};
		};

		struct party_budget
		{
			const game::SessionData* session{};
			std::uint64_t session_id{};
			std::array<receiver_budget, 48> receivers{};
		};

		constexpr auto relay_packets_per_talker = 64;
		constexpr auto relay_bytes_per_receiver = 128 * 1024;

		const game::dvar_t* cl_voice{};
		const game::dvar_t* sv_voice{};

		bool capture_enabled{true};

		std::array<roster_query, 3> roster_queries{};
		std::array<roster::permission, 3> roster_permissions{};
		std::array<roster::reply_limiter, 3> roster_reply_limits{};
		std::mutex relay_budget_mutex;
		std::array<party_budget, 3> relay_budgets{};
		std::array<std::chrono::steady_clock::time_point, 2> dedicated_send_expires{};

		utils::hook::detour update_secure_address_hook;
		utils::hook::detour start_capture_hook;
		utils::hook::detour send_local_voice_hook;
		utils::hook::detour play_voice_hook;

		bool same_raw_peer(const game::netadr_s& a, const game::netadr_s& b)
		{
			return network::is_raw_address(&a) && network::is_raw_address(&b)
				&& a.addr == b.addr && a.port == b.port;
		}

		bool is_local_user(const std::uint64_t xuid)
		{
			return utils::hook::invoke<int>(0x7897A0_g, xuid) >= 0;
		}

		void update_secure_address(game::SessionData* session, const unsigned char member,
			const std::uint32_t* handle, const std::uint16_t port)
		{
			// Native secure-address refresh treats the invalid handle as local. Keep
			// an endpoint learned from the host or an actual packet intact instead.
			if (session && member < 48 && session->members[member].active
				&& network::is_raw_address(&session->members[member].address)
				&& *handle == *reinterpret_cast<const std::uint32_t*>(0xF9D514_g))
			{
				return;
			}

			update_secure_address_hook.invoke<void>(session, member, handle, port);
		}

		game::PartyData* party_for_session(const game::SessionData* session)
		{
			if (!session)
			{
				return nullptr;
			}

			for (auto i = 0; i < 3; ++i)
			{
				auto* party = game::Lobby_GetPartyData(i);
				if (party && party->session == session)
				{
					return party;
				}
			}

			return nullptr;
		}

		std::uint64_t host_xuid(const game::PartyData* party)
		{
			const auto host = party->hostIndex;
			if (host >= 48 || !party->session->members[host].active)
			{
				return 0;
			}

			return party->session->members[host].xuid;
		}

		bool has_remote_raw_host(const game::SessionData* session)
		{
			auto* party = party_for_session(session);
			return party && network::is_raw_address(&party->hostAddress) && !game::Party_AreWeHost(party);
		}

		bool is_raw_voice_member(const game::SessionData* session, const unsigned int index)
		{
			return session && index < 48 && session->members[index].active
				&& (network::is_raw_address(&session->members[index].address) || has_remote_raw_host(session));
		}

		bool is_local_voice_member(const game::SessionData* session, const unsigned char index)
		{
			if (has_remote_raw_host(session))
			{
				return index < 48 && session->members[index].active && is_local_user(session->members[index].xuid);
			}

			return utils::hook::invoke<bool>(0x6FF6D0_g, session, index);
		}

		std::uint64_t local_voice_members(const game::SessionData* session)
		{
			if (!has_remote_raw_host(session))
			{
				return utils::hook::invoke<std::uint64_t>(0x827330_g, session);
			}

			std::uint64_t local_members{};
			for (auto i = 0u; i < 48; ++i)
			{
				if (session->members[i].active && is_local_user(session->members[i].xuid))
				{
					local_members |= 1ULL << i;
				}
			}

			return local_members;
		}

		std::uint64_t voice_peer_members(const game::SessionData* session, const unsigned char index)
		{
			// A raw client can see loopback placeholders for unrelated remote players.
			if (index < 48 && session->members[index].address.type == game::NA_LOOPBACK
				&& has_remote_raw_host(session))
			{
				return is_local_user(session->members[index].xuid) ? local_voice_members(session) : 1ULL << index;
			}

			return utils::hook::invoke<std::uint64_t>(0x827220_g, session, index);
		}

		unsigned char split_voice_member(const game::SessionData* session, const unsigned char index)
		{
			if (index < 48 && session->members[index].address.type == game::NA_LOOPBACK
				&& has_remote_raw_host(session))
			{
				const auto others = voice_peer_members(session, index) & ~(1ULL << index);
				return others ? static_cast<unsigned char>(std::countr_zero(others)) : 0xFF;
			}

			return utils::hook::invoke<unsigned char>(0x8273F0_g, session, index);
		}

		int compare_peer_addresses(const game::netadr_s* a, const game::netadr_s* b)
		{
			if (network::is_raw_address(a) && network::is_raw_address(b))
			{
				// Split-screen clients share one physical peer, but separate UDP ports do not.
				return a->addr == b->addr && a->port == b->port;
			}

			return utils::hook::invoke<int>(0x66DBD0_g, a, b);
		}

		bool resolve_peer_address(game::netadr_s* address)
		{
			if (network::is_raw_address(address))
			{
				return true;
			}

			return utils::hook::invoke<bool>(0x802650_g, address);
		}

		int is_loopback_peer(const std::uint32_t* ip)
		{
			// This call site passes &netadr_s::addr. A raw 127.0.0.1 endpoint
			// may be another client process, rather than the stock local-peer marker.
			const auto* address = reinterpret_cast<const game::netadr_s*>(
				reinterpret_cast<const char*>(ip) - offsetof(game::netadr_s, addr));

			return !network::is_raw_address(address) && utils::hook::invoke<int>(0x75F950_g, ip);
		}

		void allow_raw_voice_members(utils::hook::assembler& a)
		{
			const auto accept = a.new_label();
			// At 0x87DA9, RAX is the secure handle, R15 the session and SIL the member.
			// Retain the native team, death, proximity and mute checks after this gate.
			a.jnz(accept);
			a.mov(rcx, r15);
			a.movzx(edx, sil);
			a.call_aligned(is_raw_voice_member);
			a.test(al, al);
			a.jnz(accept);
			a.xor_(eax, eax);
			a.jmp(0x88031_g);

			a.bind(accept);
			a.jmp(0x87DAF_g);
		}

		bool same_voice_peer(const game::netadr_s& member, const game::netadr_s& from)
		{
			// A secure handle and a raw endpoint are distinct identities even if
			// the native comparison happens to return the same address.
			if (network::is_raw_address(&from))
			{
				return same_raw_peer(member, from);
			}

			return !network::is_raw_address(&member) && game::NET_CompareAdr(&member, &from);
		}

		bool matches_member(const game::SessionData* session, const unsigned int index,
			const game::netadr_s& from)
		{
			return session && index < 48 && session->members[index].active
				&& same_voice_peer(session->members[index].address, from);
		}

		bool uses_raw_voice(const game::SessionData* session)
		{
			const auto* party = party_for_session(session);
			const auto& members = session->members;
			return (party && network::is_raw_address(&party->hostAddress))
				|| std::any_of(std::begin(members), std::end(members), [](const game::SessionMember& member)
				{
					return member.active && network::is_raw_address(&member.address);
				});
		}

		bool is_active_session(const game::SessionData* session)
		{
			return session && session->active
				&& local_voice_members(session) != 0;
		}

		bool is_voice_enabled(game::PartyData* party)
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

		bool is_session_voice_enabled(const game::SessionData* session)
		{
			return is_voice_enabled(party_for_session(session));
		}

		void test_voice_connectivity(game::SessionData* session, const int controller, const int local_client)
		{
			if (!uses_raw_voice(session))
			{
				utils::hook::invoke<void>(0x827D40_g, session, controller, local_client);
			}
		}

		std::uint64_t physical_recipients(const game::PartyData* party, std::uint64_t recipients)
		{
			// A split-screen machine plays the speaker once. Retain one eligible
			// destination, and ignore unresolved remote slots during host migration.
			const auto* session = party->session;
			std::uint64_t destinations{};
			while (recipients)
			{
				const auto index = static_cast<unsigned char>(std::countr_zero(recipients));
				recipients &= recipients - 1;

				const auto& member = session->members[index];
				if (!member.active || (member.address.type == game::NA_LOOPBACK
					&& index != party->hostIndex && !is_local_user(member.xuid)))
				{
					continue;
				}

				destinations |= 1ULL << index;
				if (recipients)
				{
					recipients &= ~voice_peer_members(session, index);
				}
			}

			return destinations;
		}

		void build_voice_routes(game::PartyData* party, const unsigned int local_client,
			const unsigned char talker, std::uint64_t* routes)
		{
			if (!uses_raw_voice(party->session))
			{
				utils::hook::invoke<void>(0x4674D0_g, party, local_client, talker, routes);
				return;
			}

			const auto* session = party->session;
			const auto hosting = game::Party_AreWeHost(party);
			if (!is_voice_enabled(party)
				|| (!hosting && !matches_member(session, party->hostIndex, party->hostAddress)))
			{
				return;
			}

			// The caller clears the table. Preserve native per-listener eligibility
			// before choosing transport, including team, proximity and mute rules.
			std::uint64_t recipients{};
			for (unsigned char i = 0; i < 48; ++i)
			{
				if (i != talker && session->members[i].active
					&& utils::hook::invoke<bool>(0x87AD0_g, party, local_client, i))
				{
					recipients |= 1ULL << i;
				}
			}

			if (!hosting)
			{
				routes[party->hostIndex] = recipients;
				return;
			}

			recipients = physical_recipients(party, recipients);
			while (recipients)
			{
				const auto i = std::countr_zero(recipients);
				routes[i] = 1ULL << i;
				recipients &= recipients - 1;
			}
		}

		std::uint64_t start_capture(void* capture)
		{
			// Use the native failed-start cleanup when capture is disabled. It frees
			// the temporary buffer and returns its slot to the native capture pool.
			if (!capture_enabled || !cl_voice->current.enabled)
			{
				return 0xFFFFFFFF;
			}

			return start_capture_hook.invoke<std::uint64_t>(capture);
		}

		void update_capture(const game::SessionData* session)
		{
			const auto enabled = cl_voice->current.enabled && is_session_voice_enabled(session);
			if (enabled != capture_enabled)
			{
				// 0x7B1A60 consumes this native reset flag, stopping capture and clearing
				// playback buffers before reopening audio. Do not retain pre-toggle PCM
				// or encoded microphone frames for transmission after re-enabling.
				*reinterpret_cast<bool*>(0xD8B08C0_g) = true;
				*reinterpret_cast<int*>(0xA6070E4_g) = 0;
				*reinterpret_cast<int*>(0x8BDAA98_g) = 0;
				capture_enabled = enabled;
			}

			utils::hook::invoke<void>(0x7B1A60_g);
		}

		bool send_local_voice(const int local_client)
		{
			return cl_voice->current.enabled && capture_enabled
				&& send_local_voice_hook.invoke<bool>(local_client);
		}

		void replenish_dedicated_send_budget(const int local_client,
			const std::chrono::steady_clock::time_point now)
		{
			if (!game::environment::is_dedicated() || local_client < 0
				|| static_cast<std::size_t>(local_client) >= dedicated_send_expires.size())
			{
				return;
			}

			std::lock_guard lock(relay_budget_mutex);
			auto& expires = dedicated_send_expires[local_client];
			if (now >= expires)
			{
				// The client frame at 0x468C90 resets this native counter every second.
				// Dedicated mode skips that audio frame but still uses 0x4686F0 to relay.
				auto* count = reinterpret_cast<int*>(0x8BDAAA0_g) + local_client * (0xA38 / sizeof(int));
				*count = 0;
				expires = now + std::chrono::seconds{1};
			}
		}

		bool allow_host_voice(const game::SessionData* session, const packets::header& header,
			const unsigned int recipient, const unsigned int size, const voice_origin origin,
			const std::chrono::steady_clock::time_point now)
		{
			// Raw peers share a budget by IP and port. Secure peers share one by handle.
			const auto& address = session->members[recipient].address;
			receiver_key peer{address.addrHandleIndex};
			if (network::is_raw_address(&address))
			{
				peer.ip = address.addr;
				peer.port = address.port;
			}

			std::lock_guard lock(relay_budget_mutex);
			auto& budget = relay_budgets[header.party];
			if (budget.session != session || budget.session_id != session->sessionId)
			{
				budget = {session, session->sessionId};
			}

			auto receiver = std::ranges::find_if(budget.receivers, [&](const receiver_budget& entry)
			{
				return entry.expires > now && entry.peer == peer;
			});

			if (receiver == budget.receivers.end())
			{
				receiver = std::ranges::find_if(budget.receivers, [&](const receiver_budget& entry)
				{
					return entry.expires <= now;
				});

				if (receiver == budget.receivers.end())
				{
					return false;
				}

				*receiver = {now + std::chrono::seconds{1}, peer};
			}

			auto& bytes = origin == voice_origin::microphone ? receiver->microphone_bytes : receiver->relay_bytes;
			if (receiver->packets[header.talker] >= relay_packets_per_talker
				|| size > relay_bytes_per_receiver - bytes)
			{
				return false;
			}

			++receiver->packets[header.talker];
			bytes += size;
			return true;
		}

		template <voice_origin origin>
		bool send_voice_packet(game::PartyData* party, const int local_client, const game::netsrc_t source,
			const unsigned char member, game::msg_t* message, const bool limited)
		{
			if (!is_voice_enabled(party) || member >= 48 || !message || message->overflowed
				|| !message->data || message->cursize < 2 || message->cursize > message->maxsize)
			{
				return false;
			}

			// Both call sites supply a native-built "v\0" message. Frame lengths were
			// checked on receipt or produced by the local encoder.
			packets::header header{};
			const std::string_view data{message->data + 2, static_cast<std::size_t>(message->cursize - 2)};
			if (!packets::read_header(data, header) || game::Lobby_GetPartyData(header.party) != party
				|| !party->session->members[header.talker].active)
			{
				return false;
			}

			const auto hosting = game::Party_AreWeHost(party);
			const auto raw_party = uses_raw_voice(party->session);
			if (raw_party && !hosting
				&& (origin == voice_origin::relay || member != party->hostIndex
					|| !matches_member(party->session, member, party->hostAddress)))
			{
				// Report a handled send so native does not retry a disallowed hop.
				return true;
			}

			if (hosting)
			{
				const auto now = std::chrono::steady_clock::now();
				replenish_dedicated_send_budget(local_client, now);

				if (raw_party && !allow_host_voice(party->session, header, member, message->cursize, origin, now))
				{
					return true;
				}
			}

			// The raw path uses the direct native sender for the selected hop only.
			const auto sender = raw_party ? 0x4686F0_g : 0x468560_g;
			return utils::hook::invoke<bool>(sender, party, local_client, source, member,
				message, limited && !(hosting && raw_party));
		}

		int send_voice_datagram(const game::netsrc_t source, const game::netadr_s* to,
			const char* data, const int size, const bool limited)
		{
			const auto result = utils::hook::invoke<int>(0x66E1F0_g, source, to, data, size, limited);
			if (result >= 0 || size < 2 || data[0] != 'v' || data[1] != '\0')
			{
				return result;
			}

			packets::header header{};
			if (!packets::read_header({data + 2, static_cast<std::size_t>(size - 2)}, header))
			{
				return result;
			}

			// Returning an error here lets the native sender retry at a different address.
			const auto* party = game::Lobby_GetPartyData(header.party);
			if (party && party->session && uses_raw_voice(party->session))
			{
				return 0;
			}

			return result;
		}

		bool forward_party_message(game::PartyData* party, const int local_client, const unsigned char member,
			const char* data, const int size, const bool limited, const int allow_relay)
		{
			// This native dispatcher forwards from our endpoint and loses the sender identity.
			// Only the party migration and user-group producers use this envelope.
			if (!data || size <= 0 || size > 2048
				|| !packets::is_party_relay_payload({data, static_cast<std::size_t>(size)}))
			{
				return false;
			}

			return utils::hook::invoke<bool>(0x191E00_g, party, local_client, member, data, size, limited, allow_relay);
		}

		void charge_native_send(utils::hook::assembler& a)
		{
			// At 0x46879C, SIL is the native limit flag and R15 is the outgoing msg_t.
			// Only host-budgeted speech sends "v\0" with this flag clear. Charging it
			// again can silence the same local client while it plays in a second party.
			const auto charge = a.new_label();
			const auto check_message = a.new_label();
			const auto done = a.new_label();
			a.test(sil, sil);
			a.jnz(charge);
			a.cmp(dword_ptr(r15, offsetof(game::msg_t, cursize)), 2);
			a.jge(check_message);

			a.bind(charge);
			a.inc(eax);
			a.mov(dword_ptr(r12, rdx), eax);
			a.jmp(done);

			a.bind(check_message);
			a.mov(rcx, ptr(r15, offsetof(game::msg_t, data)));
			a.test(rcx, rcx);
			a.jz(charge);
			a.cmp(word_ptr(rcx), 'v');
			a.jne(charge);

			a.bind(done);
			a.mov(rcx, rbx);
			a.jmp(0x4687A5_g);
		}

		int play_voice(game::SessionData* session, const unsigned char member, const void* data,
			const int size, const int volume, const unsigned int local_client)
		{
			if (!cl_voice->current.enabled || !is_session_voice_enabled(session))
			{
				return 0;
			}

			return play_voice_hook.invoke<int>(session, member, data, size, volume, local_client);
		}

		void send_roster(const game::netadr_s& from, const std::string_view& data)
		{
			roster::request request{};
			if (!network::is_raw_address(&from) || !roster::read_request(data, request))
			{
				return;
			}

			auto* party = game::Lobby_GetPartyData(static_cast<int>(request.party));
			auto* session = party ? party->session : nullptr;
			if (!is_active_session(session) || session->sessionId != request.session
				|| !game::Party_AreWeHost(party))
			{
				return;
			}

			const auto requester = std::find_if(std::begin(session->members), std::end(session->members),
				[&](const game::SessionMember& member)
				{
					return member.active && member.xuid == request.requester && same_raw_peer(member.address, from);
				});

			if (requester == std::end(session->members)
				|| !roster_reply_limits[request.party].allow(from.addr, from.port, std::chrono::steady_clock::now()))
			{
				return;
			}

			roster::policy response{sv_voice->current.enabled, std::nullopt};
			for (auto i = 0u; response.enabled && i < 48; ++i)
			{
				const auto& member = session->members[i];
				if (i != party->hostIndex && member.active && member.address.type == game::NA_LOOPBACK
					&& is_local_user(member.xuid))
				{
					response.guest = roster::host_member{
						i, static_cast<unsigned int>(member.address.localNetID), member.xuid
					};
					break;
				}
			}

			network::send(from, "s2x_voiceRosterResponse", roster::write_response(request, response));
		}

		void receive_roster(const game::netadr_s& from, const std::string_view& data)
		{
			roster::request response{};
			roster::policy policy;
			if (!network::is_raw_address(&from) || !roster::read_response(data, response, policy))
			{
				return;
			}

			auto& query = roster_queries[response.party];
			auto* party = game::Lobby_GetPartyData(static_cast<int>(response.party));
			auto* session = party ? party->session : nullptr;
			if (!is_active_session(session) || game::Party_AreWeHost(party) || session->sessionId != response.session)
			{
				return;
			}

			if (query.request.session != response.session || query.request.challenge != response.challenge
				|| query.request.requester != response.requester || query.host_xuid != host_xuid(party)
				|| !is_local_user(response.requester) || !same_raw_peer(query.host, from)
				|| !same_raw_peer(party->hostAddress, from) || std::chrono::steady_clock::now() >= query.expires)
			{
				return;
			}

			roster_permissions[response.party] = {response.session, query.host_xuid, from.addr, from.port,
				policy.enabled, std::chrono::steady_clock::now() + 6s};
			query = {};

			if (!policy.enabled || is_local_user(host_xuid(party)))
			{
				return;
			}

			// The native sender addresses the primary host by slot. Both its identity
			// and endpoint were checked against the outstanding query above.
			utils::hook::invoke<bool>(0x700680_g, session, party->hostIndex, &party->hostAddress);

			if (!policy.guest)
			{
				return;
			}

			const auto& guest = *policy.guest;
			const auto& member = session->members[guest.index];
			if (guest.index == party->hostIndex || !member.active || member.xuid != guest.xuid
				|| is_local_user(guest.xuid))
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

				if (!is_active_session(session) || game::Party_AreWeHost(party)
					|| !host_xuid(party) || !network::is_raw_address(&party->hostAddress))
				{
					continue;
				}

				const auto local = std::find_if(std::begin(session->members), std::end(session->members),
					[](const game::SessionMember& member)
					{
						return member.active && is_local_user(member.xuid);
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

				network::send(query.host, "s2x_voiceRoster", roster::write_request(query.request));
			}
		}
	}

	void reset_roster_queries()
	{
		roster_queries = {};
		roster_permissions = {};

		std::lock_guard lock(relay_budget_mutex);
		relay_budgets = {};
		dedicated_send_expires = {};
	}

	bool prepare_packet(const game::netadr_s& from, const std::string_view command, game::msg_t& message)
	{
		const auto is_voice = command == "v" || command == "V";
		const auto is_test = command == "vt" || command == "vT" || command == "Vt" || command == "VT";
		if ((!is_voice && !is_test) || game::is_local_play())
		{
			return true;
		}

		const auto raw_source = network::is_raw_address(&from);
		if (is_test)
		{
			if (raw_source)
			{
				return false;
			}

			// Secure peers still probe in stock sessions. A probe addressed to a
			// raw party must never update its member addresses.
			if (message.data && message.readcount >= 0 && message.cursize <= message.maxsize
				&& message.cursize >= 8 && message.readcount <= message.cursize - 8)
			{
				std::uint64_t session_id{};
				std::memcpy(&session_id, message.data + message.readcount, sizeof(session_id));

				for (auto i = 0; i < 3; ++i)
				{
					const auto* party = game::Lobby_GetPartyData(i);
					if (party && party->session && party->session->active
						&& party->session->sessionId == session_id && uses_raw_voice(party->session))
					{
						return false;
					}
				}
			}

			return true;
		}

		if (message.overflowed || !message.data || message.splitSize != 0 || message.readcount < 0
			|| message.cursize < message.readcount || message.cursize > message.maxsize)
		{
			return false;
		}

		const std::string_view data{message.data + message.readcount,
			static_cast<std::size_t>(message.cursize - message.readcount)};

		packets::header header{};
		if (!packets::read_voice(data, header))
		{
			return false;
		}

		auto* party = game::Lobby_GetPartyData(static_cast<int>(header.party));
		const auto* session = party ? party->session : nullptr;
		if (!raw_source && (!session || !uses_raw_voice(session)))
		{
			return true;
		}

		if (!is_active_session(session) || !is_voice_enabled(party)
			|| !session->members[header.talker].active)
		{
			return false;
		}

		if (game::Party_AreWeHost(party))
		{
			if (!header.recipients || !matches_member(session, header.talker, from))
			{
				return false;
			}

			// The native relay sends once per set bit. Preserve the upper header
			// bits and remove duplicate split-screen destinations before dispatch.
			const auto requested = header.recipients & ~voice_peer_members(session, static_cast<unsigned char>(header.talker));
			const auto allowed = match::allowed_recipients(party, header.talker, requested);
			const auto recipients = physical_recipients(party, allowed);
			std::memcpy(message.data + message.readcount, &recipients, 6);
			return recipients != 0;
		}

		if (!same_voice_peer(party->hostAddress, from) || !matches_member(session, party->hostIndex, from))
		{
			return false;
		}

		// The host clears the recipient mask when forwarding another member's speech.
		return !header.recipients || (matches_member(session, header.talker, from)
			&& (header.recipients & local_voice_members(session)));
	}

	class component final : public multiplayer_component
	{
	public:
		void post_unpack() override
		{
			sv_voice = game::Dvar_RegisterBool("sv_voice", true, game::DVAR_FLAG_SAVED);
			match::initialize();

			// Intercept only actual speech. Party control also uses the underlying sender.
			utils::hook::call(0x469683_g, send_voice_packet<voice_origin::microphone>);
			utils::hook::call(0x4691C7_g, send_voice_packet<voice_origin::relay>);
			utils::hook::call(0x46884A_g, send_voice_datagram);
			utils::hook::call(0x6FA9B_g, forward_party_message);
			utils::hook::jump(0x46879C_g, utils::hook::assemble(charge_native_send));
			utils::hook::call(0x4694CC_g, build_voice_routes);

			if (!game::environment::is_dedicated())
			{
				cl_voice = game::Dvar_RegisterBool("cl_voice", true, game::DVAR_FLAG_SAVED);
				start_capture_hook.create(0x5DBB10_g, start_capture);
				send_local_voice_hook.create(0x469300_g, send_local_voice);
				play_voice_hook.create(0x7B2240_g, play_voice);

				// This call supplies the current session in RCX; the stock callee ignores it.
				utils::hook::call(0x468D88_g, update_capture);
				scheduler::loop([]
				{
					// Stop capture even if the online voice frame is no longer running.
					if (!cl_voice->current.enabled && capture_enabled)
					{
						update_capture(nullptr);
					}
				}, scheduler::main);
			}

			// Preserve observed raw addresses across native secure-handle refreshes.
			update_secure_address_hook.create(0x6FBCA0_g, update_secure_address);

			network::on("s2x_voiceRoster", send_roster);
			network::on("s2x_voiceRosterResponse", receive_roster);

			if (!game::environment::is_dedicated())
			{
				scheduler::loop(request_rosters, scheduler::main, 2s);
			}

			utils::hook::call(0x4687D7_g, resolve_peer_address);
			utils::hook::call(0x4687FF_g, is_loopback_peer);

			for (const auto address : {0x468DB4_g, 0x4755FC_g, 0x47561E_g})
			{
				utils::hook::call(address, test_voice_connectivity);
			}

			// Eligibility, reception and mute must distinguish unknown remote
			// addresses from the two actual local controllers.
			for (const auto address : {0x87BC8_g, 0x8807E_g, 0x468F7C_g, 0x469191_g})
			{
				utils::hook::call(address, is_local_voice_member);
			}

			for (const auto address : {0x468F8C_g, 0x46945C_g, 0x469491_g})
			{
				utils::hook::call(address, local_voice_members);
			}

			for (const auto address : {0x468954_g, 0x469445_g})
			{
				utils::hook::call(address, voice_peer_members);
			}

			for (const auto address :
				{
					0x467BDE_g, 0x4683E5_g, 0x46847D_g,
					0x468534_g, 0x4689CC_g, 0x4689F6_g,
					0x468B1C_g, 0x468BD4_g, 0x468C5E_g
				})
			{
				utils::hook::call(address, split_voice_member);
			}

			for (const auto address : {0x8272CB_g, 0x827480_g, 0x827C5C_g, 0x828C5D_g})
			{
				utils::hook::call(address, compare_peer_addresses);
			}

			utils::hook::nop(0x87DA9_g, 6);
			utils::hook::jump(0x87DA9_g, utils::hook::assemble(allow_raw_voice_members));
		}
	};
}

REGISTER_COMPONENT(voice::component)
