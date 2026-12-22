#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "console/console.hpp"
#include "game/game.hpp"
#include "game/ui_scripting/types.hpp"
#include "mods.hpp"
#include "ui_scripting.hpp"
#include "weapon/animation_config.hpp"
#include "weapon/storage.hpp"

#include <utils/hook.hpp>

namespace sustained_fire
{
	namespace
	{
		using namespace weapon::animation_config;

		constexpr unsigned int rechamber = 6;
		constexpr unsigned int reload_start = 24;
		constexpr unsigned int reload_end = 25;
		constexpr unsigned int ads_fire = 7;
		constexpr unsigned int ads_lastshot = 8;
		constexpr unsigned int aimed_rechamber_action = 9;
		constexpr unsigned int toggle_bit = 0x80;
		constexpr unsigned int no_animation = ~0u;

		std::atomic_uint active_generation{};
		std::atomic_bool has_reservations{};
		bool sampling_available{};

		const game::FxEffectDef* surface_effect(const char* beam_name, const unsigned int surface,
			const game::FxEffectDef* stock_effect)
		{
			const auto name = get_surface_effect(beam_name, surface);
			if (!name)
			{
				return stock_effect;
			}

			if (name->empty())
			{
				return nullptr;
			}

			const auto effect = game::DB_FindXAssetHeader(game::ASSET_TYPE_FX, name->c_str(), false);
			if (!effect.data || game::DB_IsXAssetDefault(game::ASSET_TYPE_FX, name->c_str()))
			{
				return stock_effect;
			}

			return static_cast<const game::FxEffectDef*>(effect.data);
		}

		enum class playback_command
		{
			clear,
			time,
			rate,
			play
		};

		struct playback
		{
			unsigned int slot{};
			const game::XAnimParts* clip{};
			double position{};
			float rate{};
			playback_command command{};
			std::optional<int> start_time;
			bool can_play{};
		};

		struct playback_controls
		{
			std::shared_ptr<const weapon_config> config;
			std::map<std::string, playback> tracks;
		};

		// Lua and hand updates share controls under the profile lock. Only the engine hooks touch hands.
		std::array<std::array<playback_controls, 2>, 2> controls{};

		using animation_clips = std::array<const game::XAnimParts*, animation_slot_count>;
		using animation_times = std::array<float, animation_slot_count>;

		struct animation_state
		{
			game::DObj* model{};
			void* tree{};
			unsigned short weapon_id{};
			char player{};
			int last_time{};
			bool sampled_last_update{};
			animation_clips applied{};
		};

		struct release_animation
		{
			game::DObj* model{};
			unsigned short weapon_id{};
			int start_time{};
			double duration{};
		};

		struct hand_state
		{
			unsigned int generation{};
			bool alternate{};
			bool updated{};
			release_animation release{};
			animation_state animation{};
		};

		hand_state hands[2][2]{};

		void on_profile_changed(const bool aimed_release, const bool reservations)
		{
			static unsigned int generation{};

			controls = {};
			has_reservations = reservations;
			active_generation = (aimed_release || reservations) ? ++generation : 0;
		}

		bool alternate_mode(const game::mp::playerState_s* ps)
		{
			return (ps->weapFlags & 0x4000) != 0;
		}

		int empty_reload_type(const game::Weapon* weapon, const bool alternate, const game::mp::playerState_s* ps,
			const int hand)
		{
			constexpr int bullet = 1;
			const auto type = game::mp::BG_GetWeaponType(weapon, alternate);
			if (type == bullet || !weapon->weaponIdx)
			{
				return type;
			}

			const auto* name = weapon::registered_weapon_name(weapon->weaponIdx);
			if (!has_empty_reload(name, alternate) || alternate_mode(ps) != alternate)
			{
				return type;
			}

			const auto anim = game::mp::BG_GetReloadAnim(ps, weapon, alternate, hand, 1, false);
			return game::mp::BG_HasWeaponAnim(ps, anim, hand, false) ? bullet : type;
		}

		double release_duration(const game::mp::playerState_s* ps, const unsigned short weapon_id,
			const int hand, const bool alternate)
		{
			const auto* name = weapon::registered_weapon_name(weapon_id);
			if (!has_aimed_release(name, alternate) ||
				!game::mp::BG_HasWeaponAnim(ps, ads_rechamber, hand, false))
			{
				return 0.0;
			}

			const auto* clip = game::mp::BG_GetWeaponAnim(ps, hand, alternate, ads_rechamber, false);
			if (!clip || !std::isfinite(clip->framerate) || clip->framerate <= 0.0f)
			{
				return 0.0;
			}

			return 1000.0 * clip->numframes / clip->framerate;
		}

		void set_release_weight(game::DObj* model, const float weight, const int restart)
		{
			game::mp::XAnimSetGoalWeight(model, ads_rechamber, weight, 0.02f, 1.0f, {}, 0, restart);
		}

		const game::XAnimParts* get_clip(const game::mp::playerState_s* ps, const int hand, const unsigned int slot)
		{
			if (!game::mp::BG_HasWeaponAnim(ps, slot, hand, false))
			{
				return nullptr;
			}

			return game::mp::BG_GetWeaponAnim(ps, hand, alternate_mode(ps), slot, false);
		}

		bool playback_action(const unsigned int action)
		{
			return action <= 3 || action == ads_fire || action == ads_lastshot;
		}

		bool matches_clip(const game::XAnimParts* clip, const std::string& name)
		{
			return clip && clip->name && clip->numframes && !name.empty() && name == clip->name;
		}

		animation_clips resolve_tracks(const game::mp::playerState_s* ps, const int hand,
			const weapon_config& config)
		{
			animation_clips clips{};
			for (const auto& [slot, name] : config.tracks)
			{
				const auto* clip = get_clip(ps, hand, slot);
				if (matches_clip(clip, name))
				{
					clips[slot] = clip;
				}
			}

			if ((clips[rechamber_alt] || clips[ads_rechamber]) && get_clip(ps, hand, rechamber))
			{
				clips[rechamber_alt] = clips[ads_rechamber] = nullptr;
			}

			if ((clips[hybrid_on] && !clips[hybrid_off] && get_clip(ps, hand, hybrid_off)) ||
				(clips[hybrid_off] && !clips[hybrid_on] && get_clip(ps, hand, hybrid_on)))
			{
				clips[hybrid_on] = clips[hybrid_off] = nullptr;
			}

			const bool multiple = config.tracks.lower_bound(multiple_reload) != config.tracks.end();
			if ((multiple || clips[reload_start_alt]) &&
				(get_clip(ps, hand, reload_start) || get_clip(ps, hand, reload_end)))
			{
				clips[reload_start_alt] = nullptr;
				std::fill(clips.begin() + multiple_reload, clips.end(), nullptr);
			}
			else if (multiple)
			{
				for (auto slot = multiple_reload; slot <= last_multiple_reload; ++slot)
				{
					if (!clips[slot] && get_clip(ps, hand, slot))
					{
						std::fill(clips.begin() + multiple_reload, clips.end(), nullptr);
						break;
					}
				}
			}

			return clips;
		}

		struct layer_interval
		{
			const animation_layer* layer{};
			double time{};
			double step{};
			bool loop{};
		};

		// Integrate each smooth transition over the upcoming clip interval. The engine advances
		// the native clip after the hand update, so a long frame must use the same step as the base rate.
		double layer_scale(const layer_interval& interval, const double limit)
		{
			const auto& [layer, time, step, loop] = interval;
			const auto& curve = layer->rate_scale;
			auto [start, value] = curve.front();
			value = std::min(value, limit);

			const auto cycles = loop && time < 1.0 ? std::floor(time + step) : 0.0;
			const auto end_time = std::min(1.0, time + step - cycles);
			double extra = (value - 1.0) * (cycles + end_time - time);
			for (std::size_t i = 1; i < curve.size(); ++i)
			{
				const auto end = curve[i].first;
				const auto next = std::min(curve[i].second, limit);

				// Integral of smoothstep, including the constant part after the transition.
				const auto integral = [start, end](const double x)
				{
					const auto t = std::clamp((x - start) / (end - start), 0.0, 1.0);
					return (end - start) * t * t * t * (1.0 - 0.5 * t) + std::max(0.0, x - end);
				};

				extra += (next - value) * (cycles * integral(1.0) + integral(end_time) - integral(time));
				start = end;
				value = next;
			}

			return std::clamp(1.0 + extra / step, 0.0, limit);
		}

		layer_interval layer_playback(const game::mp::playerState_s* ps, const int hand,
			const void* tree, const animation_layer& settings, const std::int64_t elapsed)
		{
			const auto* clip = get_clip(ps, hand, settings.slot);
			if (!matches_clip(clip, settings.clip) || !std::isfinite(clip->framerate) || clip->framerate <= 0)
			{
				return {};
			}

			const auto rate = game::mp::XAnimGetRate(tree, settings.slot);
			const auto time = game::mp::XAnimGetTime(tree, settings.slot);

			// The action can outlast its clip. A finished clip keeps the layer at its base rates.
			if (!std::isfinite(rate) || rate < 0 || !(time >= 0 && time <= 1) || (rate == 0 && time < 1))
			{
				return {};
			}

			const auto step = static_cast<double>(elapsed) * rate * clip->framerate / (1000.0 * clip->numframes);
			return layer_interval{&settings, time, step, (clip->flags & 1) != 0};
		}

		// Limit the keys together before integrating to preserve relative rates across frame sizes.
		double track_scale(const playback_controls& input, const animation_clips& clips, const layer_interval& interval)
		{
			if (!interval.layer || interval.layer->rate_scale.empty() || interval.step <= 0)
			{
				return 1.0;
			}

			const auto& settings = *interval.layer;
			double fastest = 1.0;
			for (const auto& [name, track] : input.tracks)
			{
				if (track.rate && track.clip == clips[track.slot] && settings.tracks.test(track.slot))
				{
					fastest = std::max(fastest, std::abs(static_cast<double>(track.rate)));
				}
			}

			return layer_scale(interval, max_track_rate / fastest);
		}

		void sample_tracks(playback_controls& input, animation_clips& clips, const std::int64_t elapsed,
			animation_times& times, const layer_interval& interval, const int time, const bool can_sample)
		{
			const auto scale = track_scale(input, clips, interval);
			for (auto& [name, track] : input.tracks)
			{
				const auto* clip = clips[track.slot];
				if (track.clip != clip)
				{
					track = {track.slot, clip};
				}

				const bool visible = !interval.layer || interval.layer->tracks.test(track.slot);
				track.can_play = can_sample && visible && clip && std::isfinite(clip->framerate) && clip->framerate > 0;
				if (track.command == playback_command::play && (!track.can_play || track.position >= 1.0 || elapsed < 0))
				{
					track.command = playback_command::clear;
					track.position = 0;
				}

				if (track.command == playback_command::clear)
				{
					clips[track.slot] = nullptr;
					continue;
				}

				if (track.command == playback_command::play)
				{
					track.start_time = track.start_time.value_or(time);
					const auto age = static_cast<double>(time) - *track.start_time;
					track.position = std::min(1.0, age * clip->framerate / (1000.0 * clip->numframes));
				}
				else if (track.rate && elapsed > 0)
				{
					const auto rate = visible ? track.rate * scale : track.rate;
					track.position += static_cast<double>(elapsed) * rate / 1000.0;
					track.position -= std::floor(track.position);
				}

				if (!visible)
				{
					clips[track.slot] = nullptr;
				}

				times[track.slot] = static_cast<float>(track.position);
			}
		}

		void update_animations(hand_state& state, const int local_client, const game::mp::cg_t* cg, const int hand,
			const game::mp::viewModelInfo_t& viewmodel, const unsigned short weapon_id, const bool reset)
		{
			auto& animation = state.animation;
			auto* model = viewmodel.model;
			const auto* ps = &cg->predictedPlayerState;
			const bool playing = model && weapon_id && ps->health != 0 && (ps->flags & 0xC000) == 0x8000;
			auto config = playing
				? get_viewmodel(weapon::registered_weapon_name(weapon_id), state.alternate)
				: nullptr;
			if (!config && !animation.model)
			{
				return;
			}

			auto* tree = model ? game::mp::DObjGetTree(model) : nullptr;
			if (!tree)
			{
				config.reset();
			}

			const auto elapsed = static_cast<std::int64_t>(cg->time) - animation.last_time;
			const bool same_model = model && model == animation.model && tree && tree == animation.tree &&
				weapon_id == animation.weapon_id;
			const bool restart = reset || !same_model || ps->clientNum != animation.player;
			const auto action = ps->weaponState[hand].weapAnim & ~toggle_bit;
			const auto current = viewmodel.weapAnim & ~toggle_bit;
			const bool idle = action <= 1 && (current <= 1 || viewmodel.weapAnim == no_animation);
			const bool available = idle || (playback_action(action) && playback_action(current));

			layer_interval interval;
			if (config && !available && action == current)
			{
				// Accelerated sprint plays the loop clip during entry (MP 0x10426D).
				const auto accelerated = action == sprint_in_action && game::mp::BG_IsSprintAccelerated(ps);
				const auto it = config->layers.find(accelerated ? sprint_loop_action : action);
				if (it != config->layers.end())
				{
					interval = layer_playback(ps, hand, tree, it->second, elapsed);
				}
			}

			auto clips = config ? resolve_tracks(ps, hand, *config) : animation_clips{};
			animation_times times{};
			{
				const auto lock = lock_playback();
				auto& input = controls[local_client][hand];
				if (state.generation != active_generation)
				{
					config.reset();
					interval = {};
					clips = {};
				}

				if (restart || config != input.config)
				{
					input = {config};
					if (config)
					{
						for (const auto& [slot, name] : config->tracks)
						{
							input.tracks.emplace(name, playback{slot});
						}
					}
				}

				animation.sampled_last_update = available || interval.layer;
				sample_tracks(input, clips, elapsed, times, interval, cg->time, animation.sampled_last_update);
			}

			if (!same_model)
			{
				animation.applied = {};
			}

			if (current == aimed_rechamber_action || state.release.model)
			{
				animation.applied[ads_rechamber] = nullptr;
				clips[ads_rechamber] = nullptr;
			}

			animation.model = config || (same_model && !available) ? model : nullptr;
			animation.tree = tree;
			animation.weapon_id = weapon_id;
			animation.player = ps->clientNum;
			animation.last_time = cg->time;

			if (!animation.sampled_last_update)
			{
				return;
			}

			if (config && idle && !state.release.model && !config->idle[action].empty())
			{
				const auto* clip = get_clip(ps, hand, action + 1);
				if (matches_clip(clip, config->idle[action]))
				{
					game::mp::XAnimSetGoalWeight(model, action + 1, 1.0f, 0.08f, 1.0f, {}, 0, 0);
				}
			}

			for (unsigned int slot = 0; slot < clips.size(); ++slot)
			{
				auto& applied = animation.applied[slot];
				if (clips[slot])
				{
					game::mp::XAnimSetGoalWeight(model, slot, 1.0f, 0.0f, 0.0f, {}, 0, 0);
					game::mp::XAnimSetTime(tree, slot, times[slot]);
					applied = clips[slot];
				}
				else if (applied && std::exchange(applied, nullptr) == get_clip(ps, hand, slot))
				{
					game::mp::XAnimSetGoalWeight(model, slot, 0.0f, 0.0f, 0.0f, {}, 0, 0);
				}
			}
		}

		void update_viewmodel_hand(const int local_client, game::mp::cg_t* cg, const int hand)
		{
			if (static_cast<unsigned int>(local_client) >= 2 || static_cast<unsigned int>(hand) >= 2)
			{
				game::mp::CG_UpdateViewmodelHand(local_client, cg, hand);
				return;
			}

			auto& state = hands[local_client][hand];
			const auto generation = active_generation.load();
			if (!generation && !state.release.model && !state.animation.model)
			{
				game::mp::CG_UpdateViewmodelHand(local_client, cg, hand);
				return;
			}

			const auto& viewmodel = game::mp::cg_viewModelInfo[2 * local_client + hand];
			const auto* ps = &cg->predictedPlayerState;
			const auto* weapon = game::mp::BG_GetViewmodelWeapon(ps);
			const unsigned short weapon_id = weapon ? weapon->weaponIdx : 0;
			const auto previous = viewmodel.weapAnim & ~toggle_bit;
			const bool idle = (ps->weaponState[hand].weapAnim & ~toggle_bit) <= 1;
			const bool alternate = alternate_mode(ps);
			const bool same_profile = std::exchange(state.generation, generation) == generation;
			const bool same_mode = std::exchange(state.alternate, alternate) == alternate;

			double duration = 0.0;
			if (generation && idle && same_mode && (previous == ads_fire || previous == ads_lastshot) &&
				weapon_id && weapon_id == cg->previousWeapon.weaponIdx)
			{
				duration = release_duration(ps, weapon_id, hand, alternate);
			}

			// The idle scan stops at the first unfinished clip. Restore our samples after the native update.
			const auto& animation = state.animation;
			if (idle && animation.sampled_last_update && same_mode && viewmodel.weapAnim != ps->weaponState[hand].weapAnim &&
				animation.model && animation.model == viewmodel.model && animation.weapon_id == weapon_id &&
				animation.tree == game::mp::DObjGetTree(animation.model))
			{
				for (unsigned int slot = 0; slot < animation.applied.size(); ++slot)
				{
					if (animation.applied[slot] && animation.applied[slot] == get_clip(ps, hand, slot))
					{
						game::mp::XAnimSetTime(animation.tree, slot, 1.0f);
					}
				}
			}

			game::mp::CG_UpdateViewmodelHand(local_client, cg, hand);

			auto& release = state.release;
			if ((viewmodel.weapAnim & ~toggle_bit) == aimed_rechamber_action)
			{
				release = {};
				duration = 0.0;
			}

			auto* model = viewmodel.model;
			if (release.model)
			{
				const bool same_weapon = model == release.model && weapon_id == release.weapon_id;
				const auto elapsed = static_cast<std::int64_t>(cg->time) - release.start_time;
				if (!same_profile || !same_weapon || !same_mode || !idle || elapsed < 0 || elapsed >= release.duration)
				{
					if (same_weapon)
					{
						set_release_weight(model, 0.0f, 0);
					}

					release = {};
				}
			}

			if (model && duration > 0.0 && !release.model)
			{
				set_release_weight(model, 1.0f, 1);
				release = {model, weapon_id, cg->time, duration};
			}

			if (sampling_available && (has_reservations || state.animation.model))
			{
				state.updated = true;
				update_animations(state, local_client, cg, hand, viewmodel, weapon_id, !same_profile || !same_mode);
			}
		}

		void update_viewmodels(const int local_client)
		{
			game::mp::CG_UpdateViewmodels(local_client);

			if (static_cast<unsigned int>(local_client) >= 2)
			{
				return;
			}

			for (int hand = 0; hand < 2; ++hand)
			{
				auto& state = hands[local_client][hand];
				if (std::exchange(state.updated, false) || !state.generation || !state.animation.model)
				{
					continue;
				}

				const auto lock = lock_playback();
				controls[local_client][hand] = {};
				state.generation = 0;
			}
		}

		void reset_playback()
		{
			const auto lock = lock_playback();
			controls = {};
		}

		bool set_playback(const float local_client, const std::string& clip, const playback_command command,
			const float value = 0.0f)
		{
			if (!sampling_available || (local_client != 0 && local_client != 1) || clip.empty() || !std::isfinite(value) ||
				(command == playback_command::time && (value < 0 || value > 1)) ||
				(command == playback_command::rate && std::abs(value) > max_track_rate))
			{
				return false;
			}

			bool matched = false;
			const auto lock = lock_playback();
			for (auto& hand : controls[static_cast<int>(local_client)])
			{
				const auto it = hand.tracks.find(clip);
				if (it == hand.tracks.end() || !it->second.clip ||
					(command == playback_command::play && !it->second.can_play))
				{
					continue;
				}

				auto& track = it->second;
				if (command != playback_command::rate)
				{
					track.position = value;
				}

				track.rate = command == playback_command::rate ? value : 0;
				track.command = command;
				track.start_time.reset();
				matched = true;
			}

			return matched;
		}

		void install_lua_api()
		{
			reset_playback();

			const auto mods_table = ui_scripting::get_globals().get("mods").as<ui_scripting::table>();
			mods_table["setviewmodeltime"] = [](const float client, const std::string& clip, const float time)
			{
				return set_playback(client, clip, playback_command::time, time);
			};

			mods_table["setviewmodelrate"] = [](const float client, const std::string& clip, const float rate)
			{
				return set_playback(client, clip, playback_command::rate, rate);
			};

			mods_table["playviewmodelanim"] = [](const float client, const std::string& clip)
			{
				return set_playback(client, clip, playback_command::play);
			};

			mods_table["clearviewmodelanim"] = [](const float client, const std::string& clip)
			{
				return set_playback(client, clip, playback_command::clear);
			};
		}

		bool check_layout(const std::uint32_t site, const std::span<const std::uint8_t> expected)
		{
			const auto* code = reinterpret_cast<const void*>(game::relocate(site));
			if (std::memcmp(code, expected.data(), expected.size()) == 0)
			{
				return true;
			}

			console::warn("Unexpected beam surface effect layout at 0x%X.\n", site);
			return false;
		}

		void select_surface_effect(utils::hook::assembler& a)
		{
			const auto skip_residue = a.new_label();
			a.mov(rcx, qword_ptr(rbx, 0x20));
			a.mov(rcx, qword_ptr(rcx));
			a.mov(edx, ebp);
			a.mov(r8, r14);

			// The stock spacing threshold in xmm3 is still live at this site.
			a.sub(rsp, 16);
			a.movdqu(ptr(rsp), xmm3);
			a.call_aligned(sustained_fire::surface_effect);
			a.movdqu(xmm3, ptr(rsp));
			a.add(rsp, 16);

			a.mov(r14, rax);
			a.test(r14, r14);
			a.jz(skip_residue);
			a.jmp(0x15826E_g);

			a.bind(skip_residue);
			a.jmp(0x158325_g);
		}
	}

	class component final : public multiplayer_component
	{
	public:
		void post_load() override
		{
			mods::on_mod_changed([](const rapidjson::Value* metadata)
			{
				load_profile(metadata, on_profile_changed);
			});
		}

		void post_unpack() override
		{
			constexpr std::uint8_t select[] = {0x4D, 0x85, 0xF6, 0x0F, 0x84, 0xB7, 0, 0, 0, 0x4C, 0x8D, 0xBB, 0xD0, 0, 0, 0};
			constexpr std::uint8_t contact[] = {0x48, 0x8B, 0x53, 0x20, 0x48, 0x83, 0xBA, 0, 2, 0, 0, 0};

			const auto client = !game::environment::is_dedicated();
			const auto surface = client && check_layout(0x158265, select) && check_layout(0x158325, contact);
			const auto clips = weapon::check_call(0x3BFE18, game::mp::BG_HasWeaponAnim.get());
			const auto reload = clips &&
				weapon::check_call(0x3AECDB, game::mp::BG_GetWeaponType.get()) &&
				weapon::check_call(0x3BF458, game::mp::BG_GetReloadAnim.get());
			const auto viewmodel = client && clips &&
				weapon::check_call(0x5D532, game::mp::CG_UpdateViewmodelHand.get()) &&
				weapon::check_call(0xE3D4A, game::mp::XAnimSetGoalWeight.get()) &&
				weapon::check_call(0x1039E4, game::mp::BG_GetViewmodelWeapon.get()) &&
				weapon::check_call(0x3AEF1E, game::mp::BG_GetWeaponAnim.get());

			if (client)
			{
				ui_scripting::on_start(install_lua_api);
			}

			if (surface)
			{
				utils::hook::jump(0x158265_g, utils::hook::assemble(select_surface_effect));
			}

			if (reload)
			{
				utils::hook::call(0x3AECDB_g, utils::hook::assemble([](utils::hook::assembler& a)
				{
					a.mov(r8, rsi);
					a.mov(r9d, r15d);
					a.jmp(reinterpret_cast<void*>(empty_reload_type));
				}));
			}

			if (viewmodel)
			{
				sampling_available = weapon::check_call(0xFC73F, game::mp::DObjGetTree.get()) &&
					weapon::check_call(0xFC74D, game::mp::XAnimSetTime.get()) &&
					weapon::check_call(0x49DE9, game::mp::CG_UpdateViewmodels.get()) &&
					weapon::check_call(0x699F1, game::mp::CG_UpdateViewmodels.get());
				if (sampling_available)
				{
					utils::hook::call(0x49DE9_g, update_viewmodels);
					utils::hook::call(0x699F1_g, update_viewmodels);
				}

				utils::hook::call(0x5D532_g, update_viewmodel_hand);
			}
		}
	};
}

REGISTER_COMPONENT(sustained_fire::component)
