#pragma once

#include "game/game.hpp"

namespace voice::peers
{
	void initialize();

	bool is_local_user(std::uint64_t xuid);
	game::PartyData* party_for_session(const game::SessionData* session);
	std::uint64_t local_members(const game::SessionData* session);
	std::uint64_t members_on_peer(const game::SessionData* session, unsigned char index);
	bool same_peer(const game::netadr_s& member, const game::netadr_s& from);
	bool matches_member(const game::SessionData* session, unsigned int index,
		const game::netadr_s& from);
	bool uses_raw_voice(const game::SessionData* session);
	bool is_active_session(const game::SessionData* session);
	std::uint64_t physical_recipients(const game::PartyData* party, std::uint64_t recipients);
}
