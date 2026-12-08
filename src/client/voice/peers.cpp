#include <std_include.hpp>

#include "peers.hpp"

#include "component/network.hpp"

#include <utils/hook.hpp>

#include <bit>

namespace voice::peers
{
	namespace
	{
		utils::hook::detour update_secure_address_hook;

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

		bool is_loopback_slot_on_raw_client(const game::SessionData* session, const unsigned char index)
		{
			return index < 48 && session->members[index].address.type == game::NA_LOOPBACK
				&& has_remote_raw_host(session);
		}

		unsigned char split_voice_member(const game::SessionData* session, const unsigned char index)
		{
			if (is_loopback_slot_on_raw_client(session, index))
			{
				if (!is_local_user(session->members[index].xuid))
				{
					return 0xFF;
				}

				const auto others = local_members(session) & ~(1ULL << index);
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

		void test_voice_connectivity(game::SessionData* session, const int controller, const int local_client)
		{
			if (!uses_raw_voice(session))
			{
				utils::hook::invoke<void>(0x827D40_g, session, controller, local_client);
			}
		}
	}

	bool is_local_user(const std::uint64_t xuid)
	{
		return utils::hook::invoke<int>(0x7897A0_g, xuid) >= 0;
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

	std::uint64_t local_members(const game::SessionData* session)
	{
		if (!has_remote_raw_host(session))
		{
			return utils::hook::invoke<std::uint64_t>(0x827330_g, session);
		}

		std::uint64_t members{};
		for (auto i = 0u; i < 48; ++i)
		{
			if (session->members[i].active && is_local_user(session->members[i].xuid))
			{
				members |= 1ULL << i;
			}
		}

		return members;
	}

	std::uint64_t members_on_peer(const game::SessionData* session, const unsigned char index)
	{
		// A raw client can see loopback placeholders for unrelated remote players.
		if (is_loopback_slot_on_raw_client(session, index))
		{
			return is_local_user(session->members[index].xuid) ? local_members(session) : 1ULL << index;
		}

		return utils::hook::invoke<std::uint64_t>(0x827220_g, session, index);
	}

	bool same_peer(const game::netadr_s& member, const game::netadr_s& from)
	{
		// A secure handle and a raw endpoint are distinct identities even if
		// the native comparison happens to return the same address.
		if (network::is_raw_address(&from))
		{
			return network::is_raw_address(&member) && member.addr == from.addr && member.port == from.port;
		}

		return !network::is_raw_address(&member) && game::NET_CompareAdr(&member, &from);
	}

	bool matches_member(const game::SessionData* session, const unsigned int index,
		const game::netadr_s& from)
	{
		return session && index < 48 && session->members[index].active
			&& same_peer(session->members[index].address, from);
	}

	bool uses_raw_voice(const game::SessionData* session)
	{
		const auto* party = party_for_session(session);
		const auto& members = session->members;
		return (party && network::is_raw_address(&party->hostAddress))
			|| std::ranges::any_of(members, [](const game::SessionMember& member)
			{
				return member.active && network::is_raw_address(&member.address);
			});
	}

	bool is_active_session(const game::SessionData* session)
	{
		return session && session->active && local_members(session) != 0;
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
				recipients &= ~members_on_peer(session, index);
			}
		}

		return destinations;
	}

	void initialize()
	{
		// Preserve observed raw addresses across native secure-handle refreshes.
		update_secure_address_hook.create(0x6FBCA0_g, update_secure_address);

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
			utils::hook::call(address, local_members);
		}

		for (const auto address : {0x468954_g, 0x469445_g})
		{
			utils::hook::call(address, members_on_peer);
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
}
