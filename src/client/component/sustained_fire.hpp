#pragma once

#include <rapidjson/fwd.h>
#include <array>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace sustained_fire
{
	using asset_names = std::set<std::string, std::less<>>;

	struct profile
	{
		std::map<std::string, std::array<std::optional<std::string>, 3>, std::less<>> surface_effects;
		asset_names empty_reload;
		asset_names aimed_release;
	};

	profile read_profile(const rapidjson::Value& metadata);
	void set_profile(profile value);
}
