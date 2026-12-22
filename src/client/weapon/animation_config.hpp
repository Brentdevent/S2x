#pragma once

#include <rapidjson/fwd.h>

#include <array>
#include <bitset>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <shared_mutex>
#include <string>
#include <utility>
#include <vector>

namespace weapon::animation_config
{
	inline constexpr unsigned int rechamber_alt = 7;
	inline constexpr unsigned int reload_start_alt = 8;
	inline constexpr unsigned int hybrid_on = 48;
	inline constexpr unsigned int hybrid_off = 49;
	inline constexpr unsigned int ads_rechamber = 63;
	inline constexpr unsigned int multiple_reload = 90;
	inline constexpr unsigned int last_multiple_reload = 105;
	inline constexpr auto animation_slot_count = last_multiple_reload + 1;

	inline constexpr unsigned int sprint_in_action = 40;
	inline constexpr unsigned int sprint_loop_action = 42;
	inline constexpr double max_track_rate = 64.0;

	struct animation_layer
	{
		unsigned int slot{};
		std::string clip;
		std::bitset<animation_slot_count> tracks;
		std::vector<std::pair<double, double>> rate_scale;
	};

	struct weapon_config
	{
		std::map<unsigned int, animation_layer> layers;
		std::array<std::string, 2> idle;
		std::map<unsigned int, std::string> tracks;
	};

	// The callback resets playback under the same lock as the profile change.
	void load_profile(const rapidjson::Value* metadata, void (*on_change)(bool aimed_release, bool reservations));
	[[nodiscard]] std::lock_guard<std::shared_mutex> lock_playback();

	// A missing entry keeps the stock effect. An empty name disables it.
	std::optional<std::string> get_surface_effect(const char* beam_name, unsigned int surface);
	bool has_empty_reload(const char* name, bool alternate);
	bool has_aimed_release(const char* name, bool alternate);
	std::shared_ptr<const weapon_config> get_viewmodel(const char* name, bool alternate);
}
