#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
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
	struct preview_source
	{
		std::filesystem::path path;
		std::string hash;

		bool operator==(const preview_source&) const = default;
	};

	// Main thread only. A mounted map without artwork must not borrow a different installation's DDS.
	std::optional<preview_source> get_session_preview(const std::string& map);
	bool prepare_join(const utils::info_string& info, std::uint64_t attempt_id,
		const game::netadr_s& host, const std::function<void()>& reconnect);
	void cancel();
	bool active();
	bool use_active_content(const utils::info_string& info);
	void begin_map_rotation(const std::string& host, const std::string& map);

	void leave_session();
	void clear_selection();
	void restore_selection();
	void connection_failed(const std::string& reason = {});
}
