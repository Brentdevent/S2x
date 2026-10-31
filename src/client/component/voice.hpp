#pragma once

#include "game/game.hpp"

namespace voice
{
	void reset_roster_queries();
	bool is_valid_packet(const game::netadr_s& from, std::string_view command, const game::msg_t& message);
}
