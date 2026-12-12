#pragma once

#include "game/types/discord.hpp"

#include <cstddef>

namespace discord::rpc
{
	bool parse_message(game::native_discord::json_document* document, const char* source);
	std::size_t adapt_reply(char* buffer, std::size_t capacity, std::size_t length, int reply);
}
