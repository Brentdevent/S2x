#pragma once

#include <cstdint>
#include <functional>
#include <string>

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
	bool is_map_package_active(const std::string& hash);
	void begin_map_rotation(const std::string& host, const std::string& map);

	void clear_selection();
	void restore_selection();
	void connection_failed(const std::string& reason = {});
}
