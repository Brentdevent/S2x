#pragma once

#include "game/game.hpp"

namespace voice
{
	namespace match
	{
		void initialize();
		std::uint64_t allowed_recipients(const game::PartyData* party, unsigned int talker, std::uint64_t requested);
	}

	void reset_roster_queries();
	bool prepare_packet(const game::netadr_s& from, std::string_view command, game::msg_t& message);
}
