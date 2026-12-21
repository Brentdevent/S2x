#include <std_include.hpp>
#include "order_progress.hpp"

namespace demonware::order_progress
{
	bool timed(const achievement_record& record)
	{
		return achievement_kind::contract(record.kind) && record.usage_time_target.value_or(0) > 0 &&
			record.usage_time_remaining.value_or(0) > 0 &&
			*record.usage_time_remaining <= *record.usage_time_target;
	}

	bool eligible(const achievement_record& record)
	{
		return (((achievement_kind::order(record.kind) || achievement_kind::moonraven(record.name, record.kind)) &&
			!record.usage_time_target && !record.usage_time_remaining) || timed(record)) &&
			record.status == achievement_status::in_progress && record.requires_claim &&
			record.fulfilled_times == 0 && record.activation_timestamp.value_or(0) &&
			(!record.expiration_timestamp || achievement_kind::moonraven(record.name, record.kind)) &&
			!record.global_counter_id && !record.global_progress_target &&
			record.progress_target <= std::numeric_limits<std::uint16_t>::max() &&
			record.progress < record.progress_target;
	}

	bool supported(std::string_view definition, const predicate& native)
	{
		if (definition.empty())
		{
			return native.count == 0 && native.operation == 0;
		}

		if (definition.size() > 31 || !native.count || native.count > 3 ||
			(native.operation != 0 && native.operation != 1))
		{
			return false;
		}

		for (unsigned i = 0; i < native.count; ++i)
		{
			if (!definition.starts_with('('))
			{
				return false;
			}

			definition.remove_prefix(1);
			unsigned selector{};
			auto parsed = std::from_chars(definition.data(), definition.data() + definition.size(), selector);
			if (parsed.ec != std::errc{} || parsed.ptr == definition.data() + definition.size() ||
				*parsed.ptr != ':' || selector != native.selectors[i])
			{
				return false;
			}

			definition.remove_prefix(parsed.ptr - definition.data() + 1);
			std::int32_t value{};
			parsed = std::from_chars(definition.data(), definition.data() + definition.size(), value);
			if (parsed.ec != std::errc{} || parsed.ptr == definition.data() + definition.size() ||
				*parsed.ptr != ')' || static_cast<std::uint32_t>(value) != native.values[i])
			{
				return false;
			}

			definition.remove_prefix(parsed.ptr - definition.data() + 1);
			if (i + 1 == native.count)
			{
				return definition.empty();
			}

			if (!definition.starts_with(native.operation ? "||" : "&&"))
			{
				return false;
			}

			definition.remove_prefix(2);
		}

		return false;
	}

	std::optional<server_predicate> server_rule(const std::string_view name, const int kind, const int event_id,
		const std::string_view unit)
	{
		if (achievement_kind::special(kind) && event_id == 5 && unit == "AEC_UNIT_MATCHES_COMPLETED")
		{
			// Script 1128 emits end_game 1:1 for players present at the full match end.
			// _gamelogic returns before this call at round/War halftime transitions.
			return server_predicate{{0, 1, {1}, {1}}};
		}

		// These restored offers have no predicate in dwGameChallenges.csv: class 0
		// is evaluated by the retail backend, not the client's prediction cache.
		// Local policy bindings use the stock script 1128 producers: sniper
		// multi-kill 1:7, multi-kill 2:1; domCap 3:1; end_game mode/result/placement;
		// theater vendor 1:1. This is not a recovered backend rule configuration.
		// Keep the missing conditions as data and use the same predicate evaluator.
		struct rule { std::string_view name; int kind, event; server_predicate condition; };
		static constexpr rule rules[] = {
			{"contract_ch_moon_mountain", 4, 41, {{0, 1, {5}, {8}}}},
			{"contract_ch_moon_survivor", 4, 36, {{0, 1, {1}, {4}}}},
			{"contract_ch_moon_slayer", 4, 38, {{1, 2, {1, 1}, {9, 13}}}},
			{"special_ch_storm_hunter", 10, 38, {{0, 1, {1}, {21}}}},
			{"daily_ch_karloot2_1", 1, 2, {{0, 2, {1, 2}, {7, 1}}}},
			{"contract_3_multikills", 4, 2, {{0, 1, {2}, {1}}}},
			{"contract_ch_dom_caps", 4, 3, {{0, 1, {3}, {1}}}},
			{"weekly_ch_ab_warwins", 2, 5, {{0, 2, {2, 3}, {5, 1}}}},
			{"daily_ch_tdm_first", 1, 5, {{0, 2, {2, 6}, {1, 1}}}},
			{"daily_ch_theater_watch", 1, 11, {{0, 1, {1}, {1}}}},
			// _achievement_engine_z_utils: purchase event 36 uses selector 1 for
			// trap/weapon/door; special event 38 uses it for revive/stun/all doors.
			{"daily_zm_ch_traps", 8, 36, {{0, 1, {1}, {1}}}},
			{"daily_zm_ch_purchase_weapons_1", 8, 36, {{0, 1, {1}, {2}}}},
			{"weekly_zm_ch_purchase_doors_1", 9, 36, {{0, 1, {1}, {4}}}},
			{"daily_zm_ch_revives_1", 8, 38, {{0, 1, {1}, {2}}}},
			{"contract_zm_shellshock_1", 11, 38, {{0, 1, {1}, {16}}}},
			{"contract_zm_open_all_doors_1", 11, 38, {{0, 1, {1}, {22}}}},
			// _events_z reports native streaks only at round completion. The script
			// owns resets for damage, weapon use and leaving an area. These local
			// bindings use stock card requirements (5/5/10/20 waves); do not add the
			// cumulative counter on each report or count survival_wave_single (2:8).
			{"daily_zm_ch_wave_challenge_dmg_1", 8, 37, {{0, 1, {2}, {3}}, 1, 5}},
			{"daily_zm_ch_wave_challenge_shotgun_1", 8, 37, {{0, 1, {2}, {5}}, 1, 5}},
			{"contract_zm_wave_location_2", 11, 37, {{0, 3, {2, 3, 5}, {4, 9, 2}}, 1, 10}},
			{"contract_zm_wave_time_trial_1", 11, 37, {{0, 1, {2}, {1}}, 1, 20}},
			// Final Reich's Panzermorder emits 9 (casual) or 13 (hardcore), not
			// any_objective_completed (20), which belongs to stage objectives.
			{"weekly_zm_ch_objective_2", 9, 38, {{1, 2, {1, 1}, {9, 13}}}},
			// Additional bindings from MP script 1128 and _achievement_engine_z_utils.
			{"daily_ch_multi_grenade_kill", 1, 2, {{0, 2, {1, 2}, {1, 1}}}},
			{"daily_ch_multikills", 1, 2, {{0, 1, {2}, {1}}}},
			{"daily_ch_war_multikills", 1, 2, {{0, 2, {3, 2}, {5, 1}}}},
			{"daily_ch_barloot1_2", 1, 2, {{0, 2, {1, 2}, {4, 1}}}},
			{"daily_ch_brenloot0_2", 1, 2, {{0, 2, {1, 2}, {6, 1}}}},
			{"daily_ch_lewisloot0_2", 1, 2, {{0, 2, {1, 2}, {6, 1}}}},
			{"daily_ch_lugerloot0_1", 1, 2, {{0, 2, {1, 2}, {2, 1}}}},
			{"daily_ch_m1911loot0_2", 1, 2, {{0, 2, {1, 2}, {2, 1}}}},
			{"daily_ch_m30loot1_1", 1, 2, {{0, 2, {1, 2}, {3, 1}}}},
			{"daily_ch_thompsonloot0_2", 1, 2, {{0, 2, {1, 2}, {5, 1}}}},
			{"daily_ch_winchesterloot1_2", 1, 2, {{0, 2, {1, 2}, {3, 1}}}},
			{"daily_ch_winchesterloot2_1", 1, 2, {{0, 2, {1, 2}, {3, 1}}}},
			{"daily_ch_dom_caps", 1, 3, {{0, 1, {3}, {1}}}},
			{"daily_ch_collect_enemy_tags", 1, 3, {{0, 1, {2}, {1}}}},
			{"daily_ch_collect_ally_tags", 1, 3, {{0, 1, {2}, {2}}}},
			{"daily_ch_ctf_kill_carriers", 1, 3, {{0, 1, {5}, {2}}}},
			{"daily_ch_hp_kills_on_point", 1, 3, {{0, 1, {8}, {1}}}},
			{"daily_ch_sd_killer", 1, 3, {{0, 1, {7}, {1}}}},
			{"daily_ch_war_construct", 1, 3, {{0, 1, {4}, {1}}}},
			{"daily_ch_ctf_flags", 1, 3, {{0, 1, {5}, {1}}}},
			{"daily_ch_dom_points", 1, 3, {{0, 1, {3}, {1}}}},
			{"daily_ch_touchdowns", 1, 3, {{0, 1, {6}, {1}}}},
			{"daily_ch_war_kills_45", 1, 3, {{0, 1, {4}, {2}}}},
			{"daily_ch_dom_cap6", 1, 3, {{0, 1, {3}, {3}}}},
			{"daily_ch_sd_plant", 1, 3, {{0, 1, {7}, {2}}}},
			{"daily_ch_cav_caps", 1, 3, {{0, 2, {3, 130}, {1, 16384}}}},
			{"daily_ch_cav_buildables", 1, 3, {{0, 2, {4, 130}, {1, 16384}}}},
			{"daily_ch_deflect", 1, 3, {{0, 1, {11}, {3}}}},
			{"daily_ch_ab_domcaps", 1, 3, {{0, 1, {3}, {1}}}},
			{"daily_ch_ab_warbuild", 1, 3, {{0, 1, {4}, {1}}}},
			{"daily_ch_ab_kc_tags_ll", 1, 3, {{1, 2, {2, 2}, {1, 2}}}},
			{"daily_ch_ab_kc_tags_hl", 1, 3, {{1, 2, {2, 2}, {1, 2}}}},
			{"daily_ch_ab_kc_tags_lh", 1, 3, {{1, 2, {2, 2}, {1, 2}}}},
			{"daily_ch_ab_kc_tags_hh", 1, 3, {{1, 2, {2, 2}, {1, 2}}}},
			{"daily_ch_killstreak", 1, 4, {{0, 1, {1}, {1}}}},
			{"daily_ch_3_scorestreak_streak", 1, 4, {{0, 1, {2}, {1}}}},
			{"daily_ch_destroy_scorestreaks", 1, 4, {{0, 1, {2}, {3}}}},
			{"daily_ch_destroy_streaks", 1, 4, {{0, 2, {2, 130}, {3, 16384}}}},
			{"daily_ch_dom_wins", 1, 5, {{0, 2, {2, 3}, {2, 1}}}},
			{"daily_ch_tdm_wins", 1, 5, {{0, 2, {2, 3}, {1, 1}}}},
			{"daily_ch_3_1_kd", 1, 5, {{0, 1, {1}, {1}}, 4, 3}},
			{"daily_ch_play_of_the_game", 1, 5, {{0, 1, {5}, {1}}}},
			{"daily_ch_dom_first", 1, 5, {{0, 2, {2, 6}, {2, 1}}}},
			{"daily_ch_ffa_first", 1, 5, {{0, 2, {2, 6}, {6, 1}}}},
			{"daily_ch_kc_wins", 1, 5, {{0, 2, {2, 3}, {4, 1}}}},
			{"daily_ch_ctf_wins", 1, 5, {{0, 2, {2, 3}, {7, 1}}}},
			{"daily_ch_hp_wins", 1, 5, {{0, 2, {2, 3}, {3, 1}}}},
			{"daily_ch_sd_wins", 1, 5, {{0, 2, {2, 3}, {8, 1}}}},
			{"daily_ch_gridiron_wins", 1, 5, {{0, 2, {2, 3}, {9, 1}}}},
			{"daily_ch_war_wins", 1, 5, {{0, 2, {2, 3}, {5, 1}}}},
			{"daily_ch_ab_tdmwins", 1, 5, {{0, 2, {2, 3}, {1, 1}}}},
			{"daily_ch_ab_domwins", 1, 5, {{0, 2, {2, 3}, {2, 1}}}},
			{"daily_ch_ab_warwins", 1, 5, {{0, 2, {2, 3}, {5, 1}}}},
			{"daily_ch_1v1_wins", 1, 7, {{0, 1, {1}, {1}}}},
			{"daily_ch_onevonve_perfect_win", 1, 7, {{0, 2, {1, 2}, {1, 1}}}},
			{"daily_ch_grenade_tires", 1, 8, {{0, 1, {2}, {1}}}},
			{"daily_ch_pass_hidden_item", 1, 10, {{0, 1, {2}, {1}}}},
			{"daily_ch_streak_training", 1, 11, {{0, 1, {6}, {1}}}},
			{"daily_ch_watch_sd", 1, 12, {{0, 1, {1}, {2}}}},
			{"daily_ch_supply_drop_group", 1, 12, {{0, 1, {1}, {1}}, 2, 15}},
			{"weekly_ch_multi_kill", 2, 2, {{0, 1, {2}, {1}}}},
			{"weekly_ch_kills_tdm", 2, 3, {{0, 1, {1}, {1}}}},
			{"weekly_ch_scorestreak_calls", 2, 4, {{0, 1, {2}, {2}}}},
			{"weekly_ch_10killstreaks_dlc2", 2, 4, {{0, 1, {1}, {1}}}},
			{"weekly_ch_streaks_dlc2", 2, 4, {{0, 1, {2}, {2}}}},
			{"weekly_ch_cav_streaks", 2, 4, {{0, 2, {2, 130}, {2, 16384}}}},
			{"weekly_ch_wins", 2, 5, {{0, 1, {3}, {1}}}},
			{"weekly_ch_objective_wins", 2, 5, {{0, 2, {3, 10}, {1, 1}}}},
			{"weekly_ch_wins_dlc2", 2, 5, {{0, 1, {3}, {1}}}},
			{"weekly_ch_ab_tdmwins", 2, 5, {{0, 2, {2, 3}, {1, 1}}}},
			{"weekly_ch_ab_domwins", 2, 5, {{0, 2, {2, 3}, {2, 1}}}},
			{"weekly_ch_ab_globalwins", 2, 5, {{0, 1, {3}, {1}}}},
			{"weekly_ch_onevone_wins", 2, 7, {{0, 1, {1}, {1}}}},
			{"weekly_ch_range_sequence", 2, 8, {{0, 1, {1}, {1}}}},
			{"weekly_ch_rank_up", 2, 14, {{0, 1, {2}, {1}}, 1, 1}},
			{"contract_20_multikills", 4, 2, {{0, 1, {2}, {1}}}},
			{"contract_ch_type5", 4, 2, {{0, 1, {2}, {1}}}},
			{"contract_ch_blyskawica", 4, 2, {{0, 1, {2}, {1}}}},
			{"contract_ch_collect_tags", 4, 3, {{1, 2, {2, 2}, {1, 2}}}},
			{"contract_ch_cav_caps", 4, 3, {{0, 2, {3, 130}, {1, 16384}}}},
			{"contract_mp_1", 4, 5, {{0, 2, {2, 3}, {1, 1}}}},
			{"daily_zm_ch_exposive_multikills_1", 8, 35, {{0, 1, {3}, {3}}}},
			{"daily_zm_ch_perks_full", 8, 36, {{0, 2, {2, 4}, {6, 2}}, 3, 4}},
			{"daily_zm_ch_purchase_armor_1", 8, 36, {{0, 1, {1}, {5}}}},
			{"daily_zm_ch_purchase_box_1", 8, 36, {{0, 1, {1}, {3}}}},
			{"daily_zm_ch_purchases_general_1", 8, 36, {{0, 0, {}, {}}, 1, 1}},
			{"daily_zm_ch_wave_starter_weap", 8, 37, {{0, 1, {2}, {2}}, 1, 20}},
			{"daily_zm_ch_wave_challenge_1", 8, 37, {{0, 1, {2}, {1}}, 1, 25}},
			{"daily_zm_ch_wave_challenge_dmg_2", 8, 37, {{0, 1, {2}, {3}}, 1, 10}},
			{"daily_zm_ch_wave_challenge_dmg_3", 8, 37, {{0, 1, {2}, {3}}, 1, 15}},
			{"daily_zm_ch_wave_challenge_shotgun_2", 8, 37, {{0, 1, {2}, {5}}, 1, 15}},
			{"daily_zm_ch_wave_no_move_1", 8, 37, {{0, 1, {2}, {6}}, 1, 1}},
			{"daily_zm_ch_wave_no_move_2", 8, 37, {{0, 1, {2}, {6}}, 1, 5}},
			{"daily_zm_ch_wave_box_weapon_1", 8, 37, {{0, 1, {2}, {7}}, 1, 5}},
			{"daily_zm_ch_wave_box_weapon_2", 8, 37, {{0, 1, {2}, {7}}, 1, 20}},
			{"daily_zm_ch_survival_building_1", 8, 37, {{0, 1, {2}, {9}}, 1, 10}},
			{"daily_zm_ch_survival_first_room", 8, 37, {{0, 1, {2}, {10}}, 1, 5}},
			{"daily_zm_ch_survival_crouched_1", 8, 37, {{0, 1, {2}, {11}}, 1, 3}},
			{"daily_zm_ch_firestarter", 8, 38, {{0, 1, {1}, {1}}}},
			{"daily_zm_ch_teammates_revived_1", 8, 38, {{0, 2, {1, 128}, {2, 2}}}},
			{"daily_zm_ch_stuka_shutdown_1", 8, 38, {{0, 1, {1}, {11}}}},
			{"daily_zm_ch_cart_rides_1", 8, 38, {{0, 1, {1}, {12}}}},
			{"daily_zm_ch_sacrifices_2", 8, 38, {{0, 1, {1}, {18}}}},
			{"weekly_zm_ch_multikills_bombs", 9, 35, {{0, 1, {2}, {1}}}},
			{"weekly_zm_ch_waves_1", 9, 37, {{0, 1, {2}, {8}}}},
			{"weekly_zm_ch_objective_1", 9, 38, {{0, 1, {1}, {13}}}},
			{"weekly_zm_ch_objective_3", 9, 38, {{0, 1, {1}, {10}}}},
			{"weekly_zm_ch_powerup_collector_1", 9, 38, {{0, 1, {1}, {4}}}},
			{"contract_zm_ch_wave_grosten_1", 11, 37, {{0, 2, {2, 5}, {1, 1}}, 1, 20}},
			{"contract_zm_wave_location_1", 11, 37, {{0, 3, {2, 3, 5}, {4, 6, 2}}, 1, 10}},
			{"contract_zm_wave_location_3", 11, 37, {{0, 3, {2, 3, 5}, {4, 24, 3}}, 1, 10}},
			{"contract_zm_wave_location_4", 11, 37, {{0, 3, {2, 3, 5}, {4, 23, 3}}, 1, 15}},
			{"contract_zm_ch_objective_1", 11, 38, {{0, 1, {1}, {8}}}},
			{"contract_zm_revives_camo_1", 11, 38, {{0, 2, {1, 2}, {2, 1}}}},
			{"contract_zm_jolts_1", 11, 38, {{0, 2, {1, 2}, {15, 10000}}}},
			{"contract_zm_acquire_jack", 11, 38, {{0, 1, {1}, {14}}}},
			{"contract_zm_boss_perfect_1", 11, 38, {{0, 1, {1}, {5}}}},
			{"contract_zm_jolts_2", 11, 38, {{0, 2, {1, 2}, {15, 35000}}}},
			{"contract_zm_weap_upgrade_1", 11, 38, {{0, 1, {1}, {7}}}},
		};

		for (const auto& rule : rules)
		{
			if (rule.name == name && rule.kind == kind && rule.event == event_id)
			{
				return rule.condition;
			}
		}

		return {};
	}

	std::optional<event_rule> corrected_rule(const std::string_view name, const int kind)
	{
		// These TU26 card requirements disagree with their prediction rows. The
		// fields below come from script 1128 and _achievement_engine_z_utils.
		struct rule { std::string_view name; int kind; event_rule event; };
		static constexpr rule rules[] = {
			{"contract_ch_ribeyrolls", 4, {1, {{0, 2, {1, 6}, {2, 1}}}}},
			{"contract_2_headshots_dom_long", 4, {1, {{0, 2, {2, 6}, {2, 1}}}}},
			{"daily_zm_ch_kills_wave_0", 8, {34, {{0, 2, {5, 8}, {3, 0}}}}},
			// Zombie Exterminator counts kills on every map.
			{"weekly_zm_ch_kills_1", 9, {34, {}}},
			{"contract_zm_ch_shovel_kills_wave_10_plus", 11, {34, {{0, 1, {3}, {2}}, 8, 26}}},
			// Royal Flush requires five distinct zombie types (bit 25) on The Final Reich (map 2).
			{"contract_zm_ch_unique_kills_fr_1", 11, {34, {{0, 2, {5, 128}, {2, 1u << 25}}}}},
			// _events_z uses bit 28 for all heavy melee kills. Bit 27 is specific to the Ripsaw.
			{"contract_zm_ch_beheadings_1", 11, {34, {{0, 1, {128}, {1u << 28}}}}},
			// Treasure Zombies are type 10. Type 9 is the Guardian.
			{"contract_zm_treasure_1", 11, {34, {{0, 1, {2}, {10}}}}},
			{"daily_ch_riot_kills", 1, {1, {{0, 1, {1}, {15}}}}},
			{"daily_ch_bayonet_charge_kills", 1, {1, {{0, 2, {130, 130}, {2, 64}}}}},
			{"contract_35_division_skill_airborne", 4, {1, {{0, 2, {130, 130}, {4, 128}}}}},
			{"daily_zm_ch_zapper", 8, {34, {{0, 2, {2, 128}, {2, 32}}}}},
			{"daily_zm_ch_empty_clip", 8, {34, {{0, 2, {128, 3}, {64, 2}}}}},
			{"daily_ch_sd_plants", 1, {3, {{0, 1, {7}, {2}}}}},
			{"daily_ch_dom_multikill", 1, {3, {{0, 1, {3}, {2}}}}},
			{"daily_ch_war_triple_grenade", 1, {3, {{0, 1, {4}, {3}}}}},
		};

		for (const auto& rule : rules)
		{
			if (rule.kind == kind && rule.name == name)
			{
				return rule.event;
			}
		}

		return {};
	}

	bool matches(const predicate& rule, const event& occurrence)
	{
		if (rule.count > 3 || occurrence.count > 10 ||
			(rule.operation != 0 && rule.operation != 1))
		{
			return false;
		}

		if (!rule.count)
		{
			return true;
		}

		bool any{};
		for (unsigned i = 0; i < rule.count; ++i)
		{
			bool matched{};
			for (unsigned j = 0; j < occurrence.count; ++j)
			{
				if (rule.selectors[i] != occurrence.selectors[j])
				{
					continue;
				}

				matched |= rule.selectors[i] < 128 ? rule.values[i] == occurrence.values[j] : (rule.values[i] & occurrence.values[j]) != 0;
			}

			if (!matched && !rule.operation)
			{
				return false;
			}

			any |= matched;
		}

		return any;
	}

	bool matches(const server_predicate& rule, const event& occurrence)
	{
		if (!matches(rule.condition, occurrence))
		{
			return false;
		}

		if (!rule.counter_minimum)
		{
			return true;
		}

		for (unsigned i = 0; i < occurrence.count; ++i)
		{
			if (occurrence.selectors[i] == rule.counter_selector)
			{
				return occurrence.values[i] >= rule.counter_minimum &&
					occurrence.values[i] <= static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max());
			}
		}

		return false;
	}

	namespace
	{
		bool apply(achievement_record& record, const occurrence& value,
			std::vector<achievement_record>& progressed)
		{
			const auto& targets = value.targets;
			const auto& elapsed = value.elapsed;
			const auto completion_time = value.time;

			if (targets.empty() && elapsed.empty())
			{
				return false;
			}

			if (!eligible(record))
			{
				return false;
			}

			const auto same_activation = [&](const target& expected)
			{
				return record.name == expected.name && record.kind == expected.kind &&
					record.activation_timestamp == expected.activation && record.progress_target == expected.progress_target;
			};

			if (achievement_store::is_expired(record, completion_time))
			{
				record.status = achievement_status::inactive;
				record.usage_time_remaining = 0;
				return true;
			}

			bool changed{};
			if (timed(record))
			{
				const auto usage = std::ranges::find_if(elapsed, [&](const auto& value)
				{
					return same_activation(value.achievement) && value.remaining >= 0;
				});
				// Contract events require an observation of their native match clock.
				if (usage == elapsed.end())
				{
					return false;
				}

				const auto remaining = std::min(*record.usage_time_remaining, usage->remaining);
				changed = remaining != *record.usage_time_remaining;
				record.usage_time_remaining = remaining;

				// Local boundary policy: native AE expiry tests elapsed >= remaining.
				// Settle that deadline before an occurrence at the same whole second.
				// Earlier claimable completions are frozen by eligible(), including retries.
				if (!remaining)
				{
					// Inactive + zero usage is our durable expired tombstone; the native
					// listener presents it through reason=expired, not a fifth status enum.
					record.status = achievement_status::inactive;
					record.expiration_timestamp = completion_time;
					return true;
				}
			}

			if (std::ranges::find_if(targets, same_activation) == targets.end())
			{
				return changed;
			}

			++record.progress;
			if (record.progress == record.progress_target)
			{
				record.status = achievement_status::claimable;
				record.completion_timestamp = completion_time;
				record.fulfilled_times = 1;
			}

			progressed.push_back(record);
			return true;
		}
	}

	achievement_store::mutation_result settle_many(const std::vector<occurrence>& occurrences,
		std::vector<std::vector<achievement_record>>& progressed, bool& terminal_changed)
	{
		progressed.clear();
		terminal_changed = false;
		if (occurrences.empty())
		{
			return achievement_store::mutation_result::unchanged;
		}

		std::vector<std::vector<achievement_record>> staged(occurrences.size());
		bool staged_terminal{};
		const auto result = achievement_store::mutate_all([&](achievement_record& record)
		{
			bool changed{};
			for (std::size_t i = 0; i < occurrences.size(); ++i)
			{
				if (apply(record, occurrences[i], staged[i]))
				{
					changed = true;
					staged_terminal |= record.status != achievement_status::in_progress;
				}
			}

			return changed;
		});

		// A failed batch rolls back every increment and produces no notifications.
		if (result == achievement_store::mutation_result::updated)
		{
			progressed = std::move(staged);
			terminal_changed = staged_terminal;
		}

		return result;
	}
}
