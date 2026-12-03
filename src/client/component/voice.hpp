#pragma once

#include "game/game.hpp"

namespace voice
{
	void reset_roster_queries();
	bool prepare_packet(const game::netadr_s& from, std::string_view command, game::msg_t& message);
}
