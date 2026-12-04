#pragma once

#include "game/game.hpp"

namespace voice::roster
{
	void initialize();
	void reset_client_state();
	bool allows_voice(game::PartyData* party);
}
