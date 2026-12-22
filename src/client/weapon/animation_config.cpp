#include <std_include.hpp>
#include "animation_config.hpp"

#include "component/console/console.hpp"

#include <set>

namespace weapon::animation_config
{
	namespace
	{
		constexpr std::array surfaces = {"floor", "ceiling", "wall"};
		constexpr unsigned int fast_multiple_reload = 98;
		constexpr std::array idle_names = {"idle", "emptyIdle"};

		using asset_names = std::set<std::string, std::less<>>;
		using layer_settings = std::map<std::string_view, const rapidjson::Value*>;

		struct profile
		{
			std::map<std::string, std::array<std::optional<std::string>, surfaces.size()>, std::less<>> surface_effects;
			asset_names empty_reload;
			asset_names aimed_release;
			std::map<std::string, std::shared_ptr<const weapon_config>, std::less<>> viewmodels;
		};

		std::shared_mutex profile_mutex;
		profile active_profile;

		bool is_asset_name(const rapidjson::Value& value)
		{
			return value.IsString() && value.GetStringLength() &&
				std::strlen(value.GetString()) == value.GetStringLength();
		}

		bool read_names(const rapidjson::Value& section, const char* key, asset_names& names)
		{
			const auto it = section.FindMember(key);
			if (it == section.MemberEnd())
			{
				return true;
			}

			if (!it->value.IsArray())
			{
				return false;
			}

			for (const auto& item : it->value.GetArray())
			{
				if (!is_asset_name(item))
				{
					return false;
				}

				names.emplace(item.GetString(), item.GetStringLength());
			}

			return true;
		}

		bool read_surfaces(const rapidjson::Value& section, profile& result)
		{
			const auto it = section.FindMember("surfaceEffects");
			if (it == section.MemberEnd())
			{
				return true;
			}

			if (!it->value.IsObject())
			{
				return false;
			}

			for (auto member = it->value.MemberBegin(); member != it->value.MemberEnd(); ++member)
			{
				const auto& beam = *member;
				if (!is_asset_name(beam.name))
				{
					return false;
				}

				const auto [entry, inserted] = result.surface_effects.try_emplace(beam.name.GetString());
				if (!inserted)
				{
					return false;
				}

				auto& effects = entry->second;
				if (beam.value.IsFalse())
				{
					effects.fill(std::string{});
					continue;
				}

				if (!beam.value.IsObject())
				{
					return false;
				}

				for (std::size_t i = 0; i < surfaces.size(); ++i)
				{
					const auto effect = beam.value.FindMember(surfaces[i]);
					if (effect == beam.value.MemberEnd())
					{
						continue;
					}

					if (effect->value.IsFalse())
					{
						effects[i] = std::string{};
					}
					else if (is_asset_name(effect->value))
					{
						effects[i] = effect->value.GetString();
					}
					else
					{
						return false;
					}
				}
			}

			return true;
		}

		profile read_sustained_fire(const rapidjson::Value& metadata)
		{
			const auto it = metadata.FindMember("sustainedFire");
			if (it == metadata.MemberEnd())
			{
				return {};
			}

			profile result;
			const auto& section = it->value;
			if (!section.IsObject() || !read_surfaces(section, result) ||
				!read_names(section, "emptyReload", result.empty_reload) ||
				!read_names(section, "aimedRelease", result.aimed_release))
			{
				console::warn("[Mods] Invalid sustainedFire settings in meta.json.\n");
				return {};
			}

			return result;
		}

		unsigned int animation_slot(const std::string_view name)
		{
			static const std::map<std::string, unsigned int, std::less<>> slots = []
			{
				std::map<std::string, unsigned int, std::less<>> result =
				{
					{"RECHAMBER_ALT", rechamber_alt},
					{"RELOAD_START_ALT", reload_start_alt},
					{"HYBRID_SIGHT_ON", hybrid_on},
					{"HYBRID_SIGHT_OFF", hybrid_off},
					{"ADS_RECHAMBER", ads_rechamber}
				};

				// Leave the first clip in each reload sequence to the game.
				for (unsigned int i = 1; i <= last_multiple_reload - fast_multiple_reload; ++i)
				{
					const auto suffix = std::to_string(i + 1);
					result.emplace("RELOAD_MULTIPLE_" + suffix, multiple_reload + i);
					result.emplace("RELOAD_MULTIPLE_FAST_" + suffix, fast_multiple_reload + i);
				}

				return result;
			}();

			const auto it = slots.find(name);
			return it == slots.end() ? 0 : it->second;
		}

		bool read_viewmodel(const rapidjson::Value& object, weapon_config& result, const bool aimed_release)
		{
			if (!object.IsObject())
			{
				return false;
			}

			const auto reservations = object.FindMember("reservations");
			const bool nested = reservations != object.MemberEnd();
			const auto& tracks = nested ? reservations->value : object;
			if (!tracks.IsObject())
			{
				return false;
			}

			asset_names clips;
			for (auto it = tracks.MemberBegin(); it != tracks.MemberEnd(); ++it)
			{
				const std::string_view name(it->name.GetString(), it->name.GetStringLength());
				if (!nested && (name == "idle" || name == "emptyIdle"))
				{
					continue;
				}

				const auto slot = animation_slot(name);
				if (!slot || (aimed_release && slot == ads_rechamber) || !is_asset_name(it->value))
				{
					return false;
				}

				const auto* clip = it->value.GetString();
				if (!clips.emplace(clip).second || !result.tracks.emplace(slot, clip).second)
				{
					return false;
				}
			}

			std::size_t count = nested ? 1 : clips.size();
			for (std::size_t i = 0; i < idle_names.size(); ++i)
			{
				const auto it = object.FindMember(idle_names[i]);
				if (it == object.MemberEnd())
				{
					continue;
				}

				if (!is_asset_name(it->value) || clips.contains(it->value.GetString()))
				{
					return false;
				}

				result.idle[i] = it->value.GetString();
				++count;
			}

			return !clips.empty() && count == object.MemberCount();
		}

		bool read_rate_scale(const rapidjson::Value& curve, animation_layer& layer)
		{
			if (!curve.IsArray() || curve.Empty() || curve.Size() > 16)
			{
				return false;
			}

			for (const auto& key : curve.GetArray())
			{
				if (!key.IsArray() || key.Size() != 2 || !key[0].IsNumber() || !key[1].IsNumber())
				{
					return false;
				}

				const auto time = key[0].GetDouble();
				const auto scale = key[1].GetDouble();
				if (!(time >= 0 && time <= 1 && scale >= 0 && scale <= max_track_rate) ||
					(!layer.rate_scale.empty() && time <= layer.rate_scale.back().first))
				{
					return false;
				}

				layer.rate_scale.emplace_back(time, scale);
			}

			return true;
		}

		bool read_layer(const rapidjson::Value& object, const weapon_config& config, animation_layer& result)
		{
			if (!object.IsObject())
			{
				return false;
			}

			const auto clip = object.FindMember("clip");
			const auto tracks = object.FindMember("tracks");
			if (clip == object.MemberEnd() || !is_asset_name(clip->value) || tracks == object.MemberEnd() ||
				!tracks->value.IsArray() || tracks->value.Empty() || tracks->value.Size() > config.tracks.size())
			{
				return false;
			}

			asset_names names;
			if (!read_names(object, "tracks", names))
			{
				return false;
			}

			result.clip = clip->value.GetString();
			for (const auto& [slot, name] : config.tracks)
			{
				if (name == result.clip)
				{
					return false;
				}

				if (names.contains(name))
				{
					result.tracks.set(slot);
				}
			}

			if (result.tracks.count() != tracks->value.Size())
			{
				return false;
			}

			const auto curve = object.FindMember("rateScale");
			if (curve == object.MemberEnd())
			{
				return object.MemberCount() == 2;
			}

			return object.MemberCount() == 3 && read_rate_scale(curve->value, result);
		}

		bool read_layers(const rapidjson::Value& object, weapon_config& config)
		{
			if (!object.IsObject() || object.MemberCount() == 0)
			{
				return false;
			}

			// The MP dispatcher at 0x3BF870 maps player actions to different animation slots.
			static const std::map<std::string_view, std::pair<unsigned int, unsigned int>> actions =
			{
				{"DROP", {23, 39}},
				{"RAISE", {24, 36}},
				{"FIRST_RAISE", {25, 37}},
				{"INSPECTION", {26, 40}},
				{"QUICK_DROP", {36, 45}},
				{"QUICK_RAISE", {37, 44}},
				{"EMPTY_DROP", {38, 47}},
				{"EMPTY_RAISE", {39, 46}},
				{"SPRINT_IN", {sprint_in_action, 50}},
				{"SPRINT_LOOP", {sprint_loop_action, 52}},
				{"SPRINT_OUT", {43, 53}}
			};

			for (auto it = object.MemberBegin(); it != object.MemberEnd(); ++it)
			{
				const auto action = actions.find({it->name.GetString(), it->name.GetStringLength()});
				if (action == actions.end())
				{
					return false;
				}

				const auto [id, slot] = action->second;
				const auto [layer, inserted] = config.layers.try_emplace(id);
				if (!inserted || !read_layer(it->value, config, layer->second))
				{
					return false;
				}

				layer->second.slot = slot;
			}

			return true;
		}

		// A separate section lets older clients keep using the reservations.
		layer_settings read_layer_settings(const rapidjson::Value& metadata)
		{
			const auto settings = metadata.FindMember("viewmodelLayers");
			if (settings == metadata.MemberEnd())
			{
				return {};
			}

			if (!settings->value.IsObject())
			{
				console::warn("[Mods] Invalid viewmodelLayers settings in meta.json.\n");
				return {};
			}

			layer_settings layers;
			const auto& section = settings->value;
			for (auto it = section.MemberBegin(); it != section.MemberEnd(); ++it)
			{
				const std::string_view name(it->name.GetString(), it->name.GetStringLength());
				const auto [layer, inserted] = layers.emplace(name, &it->value);
				if (!inserted)
				{
					layer->second = nullptr;
				}
			}

			return layers;
		}

		bool read_viewmodels(const rapidjson::Value& section, profile& result, layer_settings& layers)
		{
			if (!section.IsObject())
			{
				return false;
			}

			for (auto it = section.MemberBegin(); it != section.MemberEnd(); ++it)
			{
				if (!is_asset_name(it->name))
				{
					return false;
				}

				const auto* name = it->name.GetString();
				auto config = std::make_shared<weapon_config>();
				if (!read_viewmodel(it->value, *config, result.aimed_release.contains(name)))
				{
					return false;
				}

				const auto layer = layers.extract(name);
				if (!layer.empty() && (!layer.mapped() || !read_layers(*layer.mapped(), *config)))
				{
					console::warn("[Mods] Invalid animation layers for %s.\n", name);
					config->layers.clear();
				}

				if (!result.viewmodels.emplace(name, std::move(config)).second)
				{
					return false;
				}
			}

			return true;
		}

		profile read_profile(const rapidjson::Value& metadata)
		{
			if (!metadata.IsObject())
			{
				return {};
			}

			auto result = read_sustained_fire(metadata);
			auto layers = read_layer_settings(metadata);
			const auto animations = metadata.FindMember("viewmodelAnimations");
			if (animations != metadata.MemberEnd() && !read_viewmodels(animations->value, result, layers))
			{
				console::warn("[Mods] Invalid viewmodelAnimations settings in meta.json.\n");
				result.viewmodels.clear();
			}
			else if (!layers.empty())
			{
				console::warn("[Mods] Unmatched viewmodelLayers entries in meta.json.\n");
			}

			return result;
		}

		bool has_animation(const asset_names& names, const char* name, const bool alternate)
		{
			if (names.empty() || !name || !*name)
			{
				return false;
			}

			return alternate ? names.contains(std::string(name) + ":alt") : names.contains(name);
		}
	}

	void load_profile(const rapidjson::Value* metadata, void (*on_change)(bool, bool))
	{
		auto next = metadata ? read_profile(*metadata) : profile{};

		std::lock_guard lock(profile_mutex);
		active_profile = std::move(next);
		on_change(!active_profile.aimed_release.empty(), !active_profile.viewmodels.empty());
	}

	std::lock_guard<std::shared_mutex> lock_playback()
	{
		return std::lock_guard(profile_mutex);
	}

	std::optional<std::string> get_surface_effect(const char* beam_name, const unsigned int surface)
	{
		if (!beam_name || surface >= surfaces.size())
		{
			return std::nullopt;
		}

		std::shared_lock lock(profile_mutex);
		const auto beam = active_profile.surface_effects.find(beam_name);
		if (beam == active_profile.surface_effects.end())
		{
			return std::nullopt;
		}

		return beam->second[surface];
	}

	bool has_empty_reload(const char* name, const bool alternate)
	{
		std::shared_lock lock(profile_mutex);
		return has_animation(active_profile.empty_reload, name, alternate);
	}

	bool has_aimed_release(const char* name, const bool alternate)
	{
		std::shared_lock lock(profile_mutex);
		return has_animation(active_profile.aimed_release, name, alternate);
	}

	std::shared_ptr<const weapon_config> get_viewmodel(const char* name, const bool alternate)
	{
		if (!name || !*name)
		{
			return {};
		}

		std::shared_lock lock(profile_mutex);
		const auto& viewmodels = active_profile.viewmodels;
		const auto it = alternate ? viewmodels.find(std::string(name) + ":alt") : viewmodels.find(name);
		return it == viewmodels.end() ? nullptr : it->second;
	}
}
