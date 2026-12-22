#include <std_include.hpp>
#include "storage.hpp"

#include "component/console/console.hpp"
#include "game/game.hpp"

#include <utils/hook.hpp>
#include <utils/nt.hpp>

namespace weapon
{
	namespace
	{
		static_assert(configstring_count <= (1u << 13)); // Explicit configstring indices in a gamestate.
		static_assert(sizeof(game::XAssetHeader) == 8);

		// Move the state after bg_weaponCompleteDefs so all native weapon lookups keep their original base.
		struct alignas(16) weapon_globals
		{
			std::uint32_t special_weapon_ids[16];
			std::uint32_t last_lookup;
			std::byte padding[12];
			alignas(16) float penetration_depths[4][62];
			bool penetration_ready;
		};

		static_assert(offsetof(weapon_globals, last_lookup) == 0x40);
		static_assert(offsetof(weapon_globals, penetration_depths) == 0x50);
		static_assert(offsetof(weapon_globals, penetration_ready) == 0x430);
		static_assert(sizeof(weapon_globals) == 0x440);

		// The engine clears 0x5008 bytes at 0x3B7D8C. Its lock follows the cache and stays in place.
		struct weapon_name_cache
		{
			std::byte entries[64][0x13C];
			std::uint32_t hashes[64];
			std::uint32_t next;
			std::uint32_t last;
		};

		static_assert(offsetof(weapon_name_cache, hashes) == 0x4F00);
		static_assert(offsetof(weapon_name_cache, next) == 0x5000);
		static_assert(offsetof(weapon_name_cache, last) == 0x5004);
		static_assert(sizeof(weapon_name_cache) == 0x5008);

		constexpr auto extra_bytes = (expanded_slots - stock_slots) * sizeof(game::XAssetHeader);
		static_assert(extra_bytes <= sizeof(weapon_globals) + sizeof(weapon_name_cache));

		template <size_t Count>
		struct client_state
		{
			std::uint32_t offsets[Count];
			char strings[0x20000];
			std::uint32_t used;
		};

		using stock_client_state = client_state<stock_configstrings>;
		static_assert(offsetof(stock_client_state, strings) == 0x6D88);
		static_assert(offsetof(stock_client_state, used) == 0x26D88);
		static_assert(sizeof(stock_client_state) == 0x26D8C);

		struct expanded_storage
		{
			weapon_globals globals;
			weapon_name_cache cache;
			std::array<const void*, expanded_slots> hud_icons;
			std::array<const char*, expanded_slots> display_names;
			std::uint32_t server[configstring_count];
			client_state<configstring_count> client;
		};

		constexpr std::uint32_t stock_icons = 0x8AFCBC8;
		constexpr std::uint32_t stock_hint_icons = 0x8AFCBA8;
		static_assert(stock_icons - stock_hint_icons == 4 * sizeof(void*));
		constexpr std::uint32_t stock_names = 0x8AFE6D8;
		constexpr std::uint32_t original_server = 0xBC54B34;
		constexpr std::uint32_t original_client = 0x2489350;
		constexpr std::uint32_t original_strings = original_client + offsetof(stock_client_state, strings);
		constexpr std::uint32_t original_used = original_client + offsetof(stock_client_state, used);
		expanded_storage* active_tables{};

		struct storage_patch
		{
			std::uint32_t site;
			std::uint32_t before;
			std::uint32_t after;
		};

		std::uint32_t rva(const void* pointer)
		{
			return static_cast<std::uint32_t>(game::derelocate(pointer));
		}

		bool check_operand(const std::uint32_t operand, const std::uint32_t expected)
		{
			std::uint32_t value{};
			std::memcpy(&value, reinterpret_cast<const void*>(game::relocate(operand)), sizeof(value));
			if (value == expected)
			{
				return true;
			}

			console::warn("Weapon operand at 0x%X is 0x%X, expected 0x%X. Keeping stock slots.\n",
				operand, value, expected);
			return false;
		}

		// The pickup material and visibility lookups share a base with non-weapon hints.
		// Only their weapon branches load the entity's weapon ID and add four slots.
		constexpr std::uint32_t pickup_index_sites[] = {0x32C6E4, 0x32E251};
		constexpr std::uint8_t pickup_index_code[] = {0x0F, 0xB7, 0x98, 0x24, 0x05, 0x00, 0x00, 0x83, 0xC3, 0x04};

		bool check_pickup_indices()
		{
			for (const auto site : pickup_index_sites)
			{
				const auto* code = reinterpret_cast<const void*>(game::relocate(site));
				if (std::memcmp(code, pickup_index_code, sizeof(pickup_index_code)) != 0)
				{
					console::warn("Unexpected weapon pickup index at 0x%X. Keeping stock slots.\n", site);
					return false;
				}
			}

			return check_operand(0x32C6F1, stock_hint_icons - 0x32C6F5) &&
				check_operand(0x32E263, stock_hint_icons - 0x32E267);
		}

		void* create_pickup_index_stub(const expanded_storage& tables)
		{
			// Keep the native hint base live and index the relocated weapon icons from it.
			const auto first_weapon = (rva(tables.hud_icons.data()) - stock_hint_icons) / sizeof(void*);
			return utils::hook::assemble([first_weapon](utils::hook::assembler& a)
			{
				a.movzx(ebx, word_ptr(rax, 0x524));
				a.add(ebx, first_weapon);
				a.ret();
			});
		}

		void patch_pickup_indices(void* stub)
		{
			for (const auto site : pickup_index_sites)
			{
				utils::hook::call(game::relocate(site), stub);
				utils::hook::nop(game::relocate(site + 5), sizeof(pickup_index_code) - 5);
			}
		}

		constexpr std::uint32_t obituary_server_limits[] = {0x5A0E62, 0x5A0EEC};
		constexpr std::uint32_t obituary_client_limit = 0x3F5E71;
		constexpr std::uint32_t obituary_melee_offset = 0x3F5E8A;
		constexpr unsigned int mod_melee = 8;
		unsigned int obituary_weapon_limit = stock_slots;

		bool check_obituary_operands(const bool dedicated)
		{
			for (const auto operand : obituary_server_limits)
			{
				if (!check_operand(operand, stock_slots))
				{
					return false;
				}
			}

			return dedicated || (check_operand(obituary_client_limit, stock_slots) &&
				check_operand(obituary_melee_offset, 0u - stock_slots - mod_melee));
		}

		expanded_storage* allocate_storage()
		{
			// The indexed penetration lookup needs an address within signed 32-bit reach
			// of the image base.
			const auto allocate = reinterpret_cast<decltype(&VirtualAlloc2)>(
				GetProcAddress(GetModuleHandleW(L"KernelBase.dll"), "VirtualAlloc2"));
			if (!allocate)
			{
				return nullptr;
			}

			const auto base = game::get_base();
			const utils::nt::library host(reinterpret_cast<HMODULE>(base));
			SYSTEM_INFO system{};
			GetSystemInfo(&system);

			const auto alignment = static_cast<std::uintptr_t>(system.dwAllocationGranularity);
			const auto end_of_image = base + host.get_optional_header()->SizeOfImage;

			MEM_ADDRESS_REQUIREMENTS range{};
			range.LowestStartingAddress = reinterpret_cast<void*>((end_of_image + alignment - 1) & ~(alignment - 1));
			range.HighestEndingAddress = reinterpret_cast<void*>(base + INT32_MAX);

			MEM_EXTENDED_PARAMETER parameter{};
			parameter.Type = MemExtendedParameterAddressRequirements;
			parameter.Pointer = &range;

			return static_cast<expanded_storage*>(allocate(GetCurrentProcess(), nullptr, sizeof(expanded_storage),
				MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE, &parameter, 1));
		}

		void* clear_server(void* sv, const int value, const size_t size)
		{
			// SV_ClearServer releases every handle before it zeroes the enclosing server object.
			std::memset(active_tables->server, 0, sizeof(active_tables->server));
			return std::memset(sv, value, size);
		}

		void parse_player_id(const char* text, std::uint64_t* id)
		{
			// The player lookup uses the end of the stock offsets for both its loop bound and its text base.
			const auto parse = reinterpret_cast<void(*)(const char*, std::uint64_t*)>(0x75FA50_g);
			parse(text + (configstring_count - stock_configstrings) * sizeof(std::uint32_t), id);
		}

		std::vector<storage_patch> build_storage_patches(expanded_storage& tables, const std::uint32_t globals_rva)
		{
			std::vector<storage_patch> patches;
			const auto patch_values = [&](std::initializer_list<std::uint32_t> sites, std::uint32_t before,
				std::uint32_t after)
			{
				for (const auto site : sites)
				{
					patches.push_back({site, before, after});
				}
			};

			const auto patch_references = [&](std::initializer_list<std::uint32_t> sites, std::uint32_t before,
				std::uint32_t after, std::uint32_t trailing_bytes = 0)
			{
				for (const auto site : sites)
				{
					const auto next = site + 4 + trailing_bytes;
					patches.push_back({site, before - next, after - next});
				}
			};

			// References to the state that used to follow the weapon table.
			const auto globals = rva(&tables.globals);
			const auto patch_global_member = [&](std::uint32_t offset, std::initializer_list<std::uint32_t> sites,
				std::uint32_t trailing_bytes = 0)
			{
				patch_references(sites, globals_rva + offset, globals + offset, trailing_bytes);
			};

			patch_global_member(0x000, {0x3A5A8F, 0x3B54C2, 0x3B70E3, 0x3B7121});
			patch_global_member(0x004, {0x3A5A97});
			patch_global_member(0x008, {0x3A5A9F});
			patch_global_member(0x00C, {0x049944, 0x1581B7, 0x3A5ABA, 0x3A5ADA, 0x3AA7B1, 0x3ADDF1, 0x3B163B});
			patch_global_member(0x010, {0x3B2B60, 0x3B54C9});
			patch_global_member(0x014, {0x3B2B68});
			patch_global_member(0x018, {0x3B2B43, 0x3BE5DE});
			patch_global_member(0x01C, {0x02F303, 0x3ADBDC});
			patch_global_member(0x020, {0x3B54D0, 0x3C28C6, 0x3C2904, 0x3C290F, 0x3EAD54, 0x568270, 0x5A0E86});
			patch_global_member(0x020, {0x3EAD40, 0x56825C, 0x5A0E70}, 1);
			patch_global_member(0x024, {0x3BE7FE});
			patch_global_member(0x028, {0x3BE806});
			patch_global_member(0x02C, {0x3BE80E});
			patch_global_member(0x030, {0x3B54D7, 0x3BE816});
			patch_global_member(0x034, {0x3A98C0});
			patch_global_member(0x038, {0x3C292B, 0x3C2969, 0x3C2974, 0x3EAD70, 0x56828C, 0x5A0EA4});
			patch_global_member(0x038, {0x3EAD5C, 0x568278, 0x5A0E8E}, 1);
			patch_global_member(0x03C, {0x3C298C, 0x3C29CE, 0x3C29D9, 0x3EAD90, 0x5682A8, 0x5A0EC2});
			patch_global_member(0x03C, {0x3EAD78, 0x568294, 0x5A0EAC}, 1);
			patch_global_member(0x040, {0x3B56DB, 0x3B5762, 0x3B57B7, 0x3B587A, 0x3B6F5F, 0x3B7039, 0x3B70EA});
			patch_global_member(0x050, {0x3B78BD});
			patch_global_member(0x148, {0x3B78D5});
			patch_global_member(0x240, {0x3B78EB});
			patch_global_member(0x338, {0x3B7901});
			patch_global_member(offsetof(weapon_globals, penetration_ready), {0x3B7881, 0x3B791B}, 1);

			constexpr std::uint32_t depths = offsetof(weapon_globals, penetration_depths);
			patch_values({0x3B609D}, globals_rva + depths, globals + depths);
			patch_values({0x3B54B3},
				stock_slots * sizeof(game::XAssetHeader), expanded_slots * sizeof(game::XAssetHeader));

			const std::uint32_t original_cache = globals_rva + sizeof(weapon_globals);
			const auto cache = rva(&tables.cache);
			constexpr std::uint32_t next = offsetof(weapon_name_cache, next);
			constexpr std::uint32_t last = offsetof(weapon_name_cache, last);
			patch_references({0x3B531F, 0x3B72C9, 0x3B7D8F, 0x3B7FB4}, original_cache, cache);
			patch_references({0x3B53B4, 0x3B543B}, original_cache + next, cache + next);
			patch_references({0x3B5318, 0x3B537A, 0x3B5435, 0x3B547E, 0x3B72A9, 0x3B7306, 0x3B7396, 0x3B8011},
				original_cache + last, cache + last);

			const auto icons = rva(tables.hud_icons.data());
			patch_values({0x038616, 0x04E574}, stock_icons, icons);
			patch_references({0x32EF64}, stock_icons, icons);
			patch_values({0x047F28, 0x048B9A, 0x048BB1, 0x04E58A, 0x04E59B, 0x3582D8},
				stock_names, rva(tables.display_names.data()));

			// Server handles, their initialization sentinel, and the count/release loops.
			const auto server = rva(tables.server);
			patch_references({0xF8496, 0x6DACD7, 0x6DADF3, 0x6DAE26, 0x6DBB02, 0x6DC8EF, 0x6DD33D},
				original_server, server);
			patch_references({0x6DBA3D}, original_server + 4, server + 4);
			patch_references({0x6DC8F6}, original_server + stock_configstrings * 4, server + configstring_count * 4);
			patch_values({0x6DACDC, 0xF84C7, 0xF86B9}, stock_configstrings, configstring_count);
			patch_values({0x576AED, 0x577FCD}, stock_configstrings, configstring_count); // Savegame read and write loops.

			// Recheck the stock NetConstStrings boundary on every iteration of the gamestate writer.
			// The stock loop jumps straight to a conditional branch and reuses the flags from its loop bound.
			patch_references({0xF86BF}, 0xF8500, 0xF84FA);

			// Client resets, full gamestate parsing, live updates and demo gamestate writing.
			const auto client = rva(&tables.client);
			const auto strings = rva(tables.client.strings);
			const auto used = rva(&tables.client.used);
			patch_references({0x688F6, 0x6C4C9, 0x6CB92, 0x6CBC4, 0x6CE17, 0x7BB89, 0x80FD5,
				0x46293F, 0x9111E1, 0x917AD5, 0x918160}, original_client, client);
			patch_values({0x791F5}, original_client, client);
			patch_references({0x6CBCB, 0x6EDA9, 0x791FC, 0x7AEAA, 0x462984, 0x911226}, original_strings, strings);
			patch_references({0x6CBB8, 0x6CC1C, 0x6CC2E, 0x6CC3F, 0x6CC49,
				0x462A7C, 0x462A9F, 0x462AB4, 0x462AC2, 0x462ACC}, original_used, used);
			patch_references({0x462958}, original_used, used, 4); // mov [rip + disp32], 1
			patch_values({0x688EF, 0x6C4CF, 0x6CA9C, 0x6CB8B, 0x6CE1D, 0x7BB8F, 0x80FDB, 0x917ACE, 0x918159},
				sizeof(stock_client_state), sizeof(tables.client));
			patch_values({0x6CBA5, 0x6CBE1, 0x46294A},
				sizeof(stock_client_state::offsets), sizeof(tables.client.offsets));
			patch_values({0x6CC53, 0x91120E, 0x91129A}, stock_configstrings, configstring_count);
			patch_values({0x6CAEB, 0x462A2A, 0x6DBAE5}, stock_configstrings - 1, configstring_count - 1);

			// Fixed stock fields keep their indices, including the last 18 player records.
			patch_references({0x6EDA2, 0x7AEA3}, original_client + 0x1310, client + 0x1310);
			patch_references({0x7E00E}, original_strings - 18 * 4, client + (stock_configstrings - 18) * 4);
			patch_references({0x7E015}, original_strings, client + stock_configstrings * 4);
			return patches;
		}
	}

	bool check_call(const std::uint32_t site, const void* target)
	{
		auto* const code = reinterpret_cast<std::uint8_t*>(game::relocate(site));
		if (*code == 0xE8 && utils::hook::follow_branch(code) == target)
		{
			return true;
		}

		console::warn("Unexpected weapon call at 0x%X.\n", site);
		return false;
	}

	bool check_animation_clips()
	{
		// Both animation components validate this same call during post_unpack.
		static const bool valid = check_call(0x3BFE18, game::mp::BG_HasWeaponAnim.get());
		return valid;
	}

	bool alternate_mode(const game::mp::playerState_s* ps)
	{
		return (ps->weapFlags & 0x4000) != 0;
	}

	void set_obituary_weapon_count(const unsigned int count)
	{
		// Kill-feed events without a weapon start at the slot limit. Keep the same base as
		// the 960-slot client on maps it can still join.
		constexpr unsigned int previous_slots = 960;
		auto limit = stock_slots;
		if (count > stock_slots)
		{
			limit = count <= previous_slots ? previous_slots : expanded_slots;
		}

		if (limit == obituary_weapon_limit)
		{
			return;
		}

		for (const auto operand : obituary_server_limits)
		{
			utils::hook::set(game::relocate(operand), limit);
		}

		if (!game::environment::is_dedicated())
		{
			utils::hook::set(game::relocate(obituary_client_limit), limit);
			utils::hook::set(game::relocate(obituary_melee_offset), 0u - limit - mod_melee);
		}

		obituary_weapon_limit = limit;
	}

	bool expand_storage(const bool dedicated)
	{
		if ((!dedicated && !check_pickup_indices()) || !check_obituary_operands(dedicated) ||
			!check_operand(0x3B7D95, sizeof(weapon_name_cache)) ||
			!check_call(0x6DAD51, reinterpret_cast<void*>(0xAB8920_g)) ||
			!check_call(0x7E02B, reinterpret_cast<void*>(0x75FA50_g)))
		{
			return false;
		}

		auto* const tables = allocate_storage();
		if (!tables)
		{
			console::warn("Could not reserve weapon and configstring storage. Keeping stock slots.\n");
			return false;
		}

		const auto* const previous_globals = game::mp::bg_weaponCompleteDefs.get() + stock_slots;
		const auto globals_rva = rva(previous_globals);
		const auto patches = build_storage_patches(*tables, globals_rva);
		for (const auto& patch : patches)
		{
			if (!check_operand(patch.site, patch.before))
			{
				VirtualFree(tables, 0, MEM_RELEASE);
				return false;
			}
		}

		auto* const pickup_stub = dedicated ? nullptr : create_pickup_index_stub(*tables);
		if (!dedicated && !pickup_stub)
		{
			VirtualFree(tables, 0, MEM_RELEASE);
			console::warn("Could not create weapon pickup hook. Keeping stock slots.\n");
			return false;
		}

		const auto* const previous_cache = reinterpret_cast<const std::byte*>(previous_globals) + sizeof(weapon_globals);
		std::memcpy(&tables->globals, previous_globals, sizeof(tables->globals));
		std::memcpy(&tables->cache, previous_cache, sizeof(tables->cache));
		std::memcpy(tables->hud_icons.data(), reinterpret_cast<const void*>(game::relocate(stock_icons)),
			stock_slots * sizeof(void*));
		std::memcpy(tables->display_names.data(), reinterpret_cast<const void*>(game::relocate(stock_names)),
			stock_slots * sizeof(void*));

		const auto* previous = reinterpret_cast<const stock_client_state*>(game::relocate(original_client));
		std::memcpy(tables->client.offsets, previous->offsets, sizeof(previous->offsets));
		std::memcpy(tables->client.strings, previous->strings, sizeof(previous->strings));
		tables->client.used = previous->used;
		std::memcpy(tables->server, reinterpret_cast<const void*>(game::relocate(original_server)),
			stock_configstrings * sizeof(tables->server[0]));

		active_tables = tables;
		for (const auto& patch : patches)
		{
			utils::hook::set(game::relocate(patch.site), patch.after);
		}

		utils::hook::call(0x6DAD51_g, clear_server);
		utils::hook::call(0x7E02B_g, parse_player_id);

		if (pickup_stub)
		{
			patch_pickup_indices(pickup_stub);
		}

		std::memset(reinterpret_cast<void*>(game::relocate(globals_rva)), 0, extra_bytes);
		return true;
	}
}
