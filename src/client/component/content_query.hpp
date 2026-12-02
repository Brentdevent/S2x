#pragma once

#include "game/game.hpp"

#include <atomic>
#include <functional>
#include <memory>
#include <string>

namespace content_query
{
	void serve(const std::function<std::shared_ptr<const std::string>(const std::string&)>& find_manifest);
	std::string fetch(const game::netadr_s& host, const std::string& hash, const std::atomic_bool& cancelled);
}
