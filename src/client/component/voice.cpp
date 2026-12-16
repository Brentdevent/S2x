#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "voice.hpp"
#include "network.hpp"
#include "scheduler.hpp"

#include "voice/ingress.hpp"
#include "voice/match.hpp"
#include "voice/packets.hpp"
#include "voice/peers.hpp"
#include "voice/roster.hpp"

#include <utils/hook.hpp>

namespace voice
{
	namespace
	{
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
		bool capture_enabled{true};

		std::mutex relay_budget_mutex;
		std::array<party_budget, 3> relay_budgets{};
		std::array<std::chrono::steady_clock::time_point, 2> dedicated_send_expires{};

		utils::hook::detour start_capture_hook;
		utils::hook::detour send_local_voice_hook;
		utils::hook::detour play_voice_hook;

		void build_voice_routes(game::PartyData* party, const unsigned int local_client,
			const unsigned char talker, std::uint64_t* routes)
		{
			if (!peers::uses_raw_voice(party->session))
			{
				utils::hook::invoke<void>(0x4674D0_g, party, local_client, talker, routes);
				return;
			}

			const auto* session = party->session;
			const auto hosting = game::Party_AreWeHost(party);
			if (!roster::allows_voice(party)
				|| (!hosting && !peers::matches_member(session, party->hostIndex, party->hostAddress)))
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

			recipients = peers::physical_recipients(party, recipients);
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
			const auto enabled = cl_voice->current.enabled && roster::allows_voice(peers::party_for_session(session));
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

		int play_voice(game::SessionData* session, const unsigned char member, const void* data,
			const int size, const int volume, const unsigned int local_client)
		{
			if (!cl_voice->current.enabled || !roster::allows_voice(peers::party_for_session(session)))
			{
				return 0;
			}

			return play_voice_hook.invoke<int>(session, member, data, size, volume, local_client);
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
			if (!roster::allows_voice(party) || member >= 48 || !message || message->overflowed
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
			const auto raw_party = peers::uses_raw_voice(party->session);
			if (raw_party && !hosting
				&& (origin == voice_origin::relay || member != party->hostIndex
					|| !peers::matches_member(party->session, member, party->hostAddress)))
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
			if (party && party->session && peers::uses_raw_voice(party->session))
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

		bool allow_connectivity_probe(const game::netadr_s& from, const game::msg_t& message)
		{
			if (network::is_raw_address(&from))
			{
				return false;
			}

			// The native handler validates stock probes. Only intercept a secure
			// peer's probe here when it identifies an active raw voice session.
			constexpr int id_size = sizeof(std::uint64_t);
			if (!message.data || message.readcount < 0 || message.cursize > message.maxsize
				|| message.cursize < id_size || message.readcount > message.cursize - id_size)
			{
				return true;
			}

			std::uint64_t session_id{};
			std::memcpy(&session_id, message.data + message.readcount, sizeof(session_id));

			for (auto i = 0; i < 3; ++i)
			{
				const auto* party = game::Lobby_GetPartyData(i);
				const auto* session = party ? party->session : nullptr;
				if (session && session->active && session->sessionId == session_id && peers::uses_raw_voice(session))
				{
					return false;
				}
			}

			return true;
		}
	}

	void reset_session_state()
	{
		ingress::reset();
		roster::reset_client_state();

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

		if (is_test)
		{
			return allow_connectivity_probe(from, message);
		}

		if (message.overflowed || !message.data || message.splitSize != 0 || message.readcount < 0
			|| message.cursize < message.readcount || message.cursize > message.maxsize)
		{
			return false;
		}

		const std::string_view data{message.data + message.readcount,
			static_cast<std::size_t>(message.cursize - message.readcount)};

		packets::header header{};
		if (!packets::read_header(data, header))
		{
			return false;
		}

		auto* party = game::Lobby_GetPartyData(static_cast<int>(header.party));
		const auto* session = party ? party->session : nullptr;
		if (!network::is_raw_address(&from) && (!session || !peers::uses_raw_voice(session)))
		{
			return packets::valid_frames(data, header.frames);
		}

		if (!peers::is_active_session(session) || !roster::allows_voice(party)
			|| !session->members[header.talker].active)
		{
			return false;
		}

		if (!game::Party_AreWeHost(party))
		{
			if (!peers::same_peer(party->hostAddress, from) || !peers::matches_member(session, party->hostIndex, from))
			{
				return false;
			}

			// The host clears the recipient mask when forwarding another member's speech.
			const bool addressed_to_us = !header.recipients || (peers::matches_member(session, header.talker, from)
				&& (header.recipients & peers::local_members(session)));
			return addressed_to_us && packets::valid_frames(data, header.frames);
		}

		if (!header.recipients || !peers::matches_member(session, header.talker, from)
			|| !packets::valid_frames(data, header.frames))
		{
			return false;
		}

		// The native relay sends once per set bit. Preserve the upper header
		// bits and remove duplicate split-screen destinations before dispatch.
		const auto speaker_slots = peers::members_on_peer(session, static_cast<unsigned char>(header.talker));
		const auto allowed = match::allowed_recipients(party, header.talker, header.recipients & ~speaker_slots);
		const auto recipients = peers::physical_recipients(party, allowed);
		std::memcpy(message.data + message.readcount, &recipients, 6);
		return recipients != 0;
	}

	class component final : public multiplayer_component
	{
	public:
		void post_unpack() override
		{
			roster::initialize();
			match::initialize();
			ingress::initialize();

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
				utils::hook::detour::create_batch({
					{start_capture_hook, 0x5DBB10_g, start_capture},
					{send_local_voice_hook, 0x469300_g, send_local_voice},
					{play_voice_hook, 0x7B2240_g, play_voice}
				});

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

			peers::initialize();
		}
	};
}

REGISTER_COMPONENT(voice::component)
