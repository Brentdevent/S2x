#pragma once

#include "game/game.hpp"

namespace voice::match
{
	void initialize();
	std::uint64_t allowed_recipients(const game::PartyData* party, unsigned int talker, std::uint64_t requested);
}
