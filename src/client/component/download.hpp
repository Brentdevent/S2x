#pragma once

#include <cstdint>
#include <functional>

namespace utils
{
	class info_string;
}

namespace game
{
	struct netadr_s;
}

namespace download
{
	bool prepare_join(const utils::info_string& info, std::uint64_t attempt_id,
		const game::netadr_s& host, const std::function<void()>& reconnect);
	void cancel();
	bool active();

	void clear_selection();
	void restore_selection();
	void connection_failed();
}
