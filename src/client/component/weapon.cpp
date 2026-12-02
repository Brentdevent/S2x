#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "game/game.hpp"

#include "console/console.hpp"
#include "fastfiles.hpp"

#include <charconv>
#include <set>
#include <unordered_map>

#include <utils/hook.hpp>
#include <utils/nt.hpp>

namespace weapon
{
	namespace
	{
		utils::hook::detour g_set_weapon_configstrings_hook;

		constexpr unsigned int stock_slots = 826;
		constexpr unsigned int weapon_configstring_base = 0x13C9;
		constexpr unsigned int weapon_count_configstring = 0x1B1F;
		unsigned int slot_count = stock_slots;

		// Keep bg_weaponCompleteDefs at its original address. Moving the globals
		// immediately after it frees 134 slots before the next engine flag.
		constexpr std::uint32_t reset_bytes_operand = 0x3B54B3;

		struct alignas(16) weapon_globals
		{
			std::uint32_t special_weapon_ids[16];
			std::uint32_t last_lookup;
			std::byte padding[12];
			alignas(16) float penetration_depths[4][62];
		};
		static_assert(offsetof(weapon_globals, last_lookup) == 0x40);
		static_assert(offsetof(weapon_globals, penetration_depths) == 0x50);
		static_assert(sizeof(weapon_globals) == 0x430); // Next byte is the engine's penetration-ready flag.
		static_assert(sizeof(game::XAssetHeader) == 8);
		constexpr std::uint32_t expanded_slots = stock_slots + sizeof(weapon_globals) / sizeof(game::XAssetHeader);
		static_assert(expanded_slots == 960);

		struct expanded_storage
		{
			weapon_globals globals;
			std::array<const void*, expanded_slots> hud_icons;
			std::array<const char*, expanded_slots> display_names;
		};

		// The HUD indexes both caches by weapon ID.
		constexpr std::uint32_t stock_icons = 0x8AFCBC8;
		constexpr std::uint32_t stock_names = 0x8AFE6D8;
		constexpr std::uint32_t icon_indices[] = {0x038616, 0x04E574};
		constexpr std::uint32_t name_indices[] = {0x047F28, 0x048B9A, 0x048BB1, 0x04E58A, 0x04E59B, 0x3582D8};
		constexpr std::uint32_t icons_relative = 0x32EF64;

		// G_SetWeaponConfigstrings gets its count twice. Configstrings 0x13C9
		// through 0x1702 are reserved for weapons, including the unused ID zero.
		constexpr std::uint32_t configstring_count_calls[] = {0x55C7E1, 0x55C845};

		unsigned int configstring_weapon_count()
		{
			return std::min(game::mp::BG_GetNumWeapons(), stock_slots);
		}

		struct member_reference
		{
			std::uint32_t operand_rva;
			std::uint16_t member_offset;
			std::uint8_t trailing_bytes; // Some compares have an immediate after the displacement.
		};

		// RIP-relative references to the relocated globals.
		constexpr member_reference relative_members[] =
		{
			{0x02F303, 0x01C, 0}, {0x049944, 0x00C, 0}, {0x1581B7, 0x00C, 0},
			{0x3A5A8F, 0x000, 0}, {0x3A5A97, 0x004, 0}, {0x3A5A9F, 0x008, 0},
			{0x3A5ABA, 0x00C, 0}, {0x3A5ADA, 0x00C, 0}, {0x3A98C0, 0x034, 0},
			{0x3AA7B1, 0x00C, 0}, {0x3ADBDC, 0x01C, 0}, {0x3ADDF1, 0x00C, 0},
			{0x3B163B, 0x00C, 0}, {0x3B2B43, 0x018, 0}, {0x3B2B60, 0x010, 0},
			{0x3B2B68, 0x014, 0}, {0x3B54C2, 0x000, 0}, {0x3B54C9, 0x010, 0},
			{0x3B54D0, 0x020, 0}, {0x3B54D7, 0x030, 0}, {0x3B56DB, 0x040, 0},
			{0x3B5762, 0x040, 0}, {0x3B57B7, 0x040, 0}, {0x3B587A, 0x040, 0},
			{0x3B6F5F, 0x040, 0}, {0x3B7039, 0x040, 0}, {0x3B70E3, 0x000, 0},
			{0x3B70EA, 0x040, 0}, {0x3B7121, 0x000, 0}, {0x3B78BD, 0x050, 0},
			{0x3B78D5, 0x148, 0}, {0x3B78EB, 0x240, 0}, {0x3B7901, 0x338, 0},
			{0x3BE5DE, 0x018, 0}, {0x3BE7FE, 0x024, 0}, {0x3BE806, 0x028, 0},
			{0x3BE80E, 0x02C, 0}, {0x3BE816, 0x030, 0}, {0x3C28C6, 0x020, 0},
			{0x3C2904, 0x020, 0}, {0x3C290F, 0x020, 0}, {0x3C292B, 0x038, 0},
			{0x3C2969, 0x038, 0}, {0x3C2974, 0x038, 0}, {0x3C298C, 0x03C, 0},
			{0x3C29CE, 0x03C, 0}, {0x3C29D9, 0x03C, 0}, {0x3EAD40, 0x020, 1},
			{0x3EAD54, 0x020, 0}, {0x3EAD5C, 0x038, 1}, {0x3EAD70, 0x038, 0},
			{0x3EAD78, 0x03C, 1}, {0x3EAD90, 0x03C, 0}, {0x56825C, 0x020, 1},
			{0x568270, 0x020, 0}, {0x568278, 0x038, 1}, {0x56828C, 0x038, 0},
			{0x568294, 0x03C, 1}, {0x5682A8, 0x03C, 0}, {0x5A0E70, 0x020, 1},
			{0x5A0E86, 0x020, 0}, {0x5A0E8E, 0x038, 1}, {0x5A0EA4, 0x038, 0},
			{0x5A0EAC, 0x03C, 1}, {0x5A0EC2, 0x03C, 0},
		};
		constexpr std::uint32_t indexed_depth_operand = 0x3B609D;
		constexpr std::uint32_t depth_offset = offsetof(weapon_globals, penetration_depths);

		std::uint32_t read_operand(const std::uint32_t rva)
		{
			std::uint32_t value;
			std::memcpy(&value, reinterpret_cast<const void*>(game::relocate(rva)), sizeof(value));
			return value;
		}

		std::uint32_t displacement(const member_reference& ref, const std::uint32_t globals_rva)
		{
			return globals_rva + ref.member_offset - (ref.operand_rva + 4u + ref.trailing_bytes);
		}

		bool is_call_to(const size_t site, const void* target)
		{
			auto* code = reinterpret_cast<std::uint8_t*>(site);
			return *code == 0xE8 && utils::hook::follow_branch(code) == target;
		}

		bool matches_layout(const std::uint32_t globals_rva)
		{
			return std::ranges::all_of(configstring_count_calls, [](const auto site)
				{
					return is_call_to(game::relocate(site), game::mp::BG_GetNumWeapons.get());
				})
				&& std::ranges::all_of(icon_indices, [](auto ref) { return read_operand(ref) == stock_icons; })
				&& std::ranges::all_of(name_indices, [](auto ref) { return read_operand(ref) == stock_names; })
				&& read_operand(icons_relative) == stock_icons - (icons_relative + 4)
				&& read_operand(reset_bytes_operand) == stock_slots * sizeof(game::XAssetHeader)
				&& read_operand(indexed_depth_operand) == globals_rva + depth_offset
				&& std::ranges::all_of(relative_members, [globals_rva](const auto& ref)
				{
					return read_operand(ref.operand_rva) == displacement(ref, globals_rva);
				});
		}

		expanded_storage* allocate_storage()
		{
			// The indexed penetration lookup needs an address within signed 32-bit reach
			// of the image base. The native instructions also use RIP-relative addresses.
			const auto allocate = reinterpret_cast<decltype(&VirtualAlloc2)>(
				GetProcAddress(GetModuleHandleW(L"KernelBase.dll"), "VirtualAlloc2"));
			if (!allocate) return nullptr;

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

		void expand_weapon_slots()
		{
			const auto defs_rva = static_cast<std::uint32_t>(game::derelocate(game::mp::bg_weaponCompleteDefs.get()));
			const auto globals_rva = static_cast<std::uint32_t>(defs_rva + stock_slots * sizeof(game::XAssetHeader));
			if (!matches_layout(globals_rva))
			{
				console::warn("Steam weapon layout differs. Keeping %u slots.\n", stock_slots);
				return;
			}
			auto* const storage = allocate_storage();
			if (!storage)
			{
				console::warn("Could not reserve storage for weapon globals. Keeping %u slots.\n", stock_slots);
				return;
			}

			auto* const previous_globals = reinterpret_cast<void*>(game::relocate(globals_rva));
			std::memcpy(&storage->globals, previous_globals, sizeof(storage->globals));
			std::memcpy(storage->hud_icons.data(), reinterpret_cast<const void*>(game::relocate(stock_icons)), stock_slots * sizeof(void*));
			std::memcpy(storage->display_names.data(), reinterpret_cast<const void*>(game::relocate(stock_names)), stock_slots * sizeof(void*));
			const auto icons_rva = static_cast<std::uint32_t>(game::derelocate(storage->hud_icons.data()));
			const auto names_rva = static_cast<std::uint32_t>(game::derelocate(storage->display_names.data()));
			for (const auto ref : icon_indices) utils::hook::set(game::relocate(ref), icons_rva);
			for (const auto ref : name_indices) utils::hook::set(game::relocate(ref), names_rva);
			utils::hook::set(game::relocate(icons_relative), icons_rva - (icons_relative + 4));
			for (const auto site : configstring_count_calls) utils::hook::call(game::relocate(site), configstring_weapon_count);

			const auto new_rva = static_cast<std::uint32_t>(game::derelocate(&storage->globals));
			for (const auto& ref : relative_members)
			{
				utils::hook::set(game::relocate(ref.operand_rva), displacement(ref, new_rva));
			}
			utils::hook::set(game::relocate(indexed_depth_operand), new_rva + depth_offset);
			utils::hook::set<std::uint32_t>(game::relocate(reset_bytes_operand), expanded_slots * sizeof(game::XAssetHeader));
			std::memset(previous_globals, 0, sizeof(storage->globals));
			slot_count = expanded_slots;
		}

		std::unordered_set<unsigned short> get_mod_zone_indices()
		{
			std::unordered_set<unsigned short> indices;
			for (const auto& zone : fastfiles::get_loaded_zones())
			{
				if (fastfiles::is_mod_zone(zone))
				{
					indices.insert(zone.index);
				}
			}

			return indices;
		}

		std::vector<std::string> get_mod_weapons()
		{
			std::vector<std::string> weapons;

			const auto mod_zones = get_mod_zone_indices();
			if (mod_zones.empty())
			{
				return weapons;
			}

			fastfiles::enum_asset_entries(game::ASSET_TYPE_WEAPON, [&](game::XAssetEntry* entry)
			{
				if (!mod_zones.contains(entry->zoneIndex))
				{
					return;
				}

				const auto* name = game::DB_GetXAssetName(&entry->asset);
				if (name && *name && *name != ',' && _stricmp(name, "none") != 0)
				{
					weapons.emplace_back(name);
				}
			}, true);

			std::ranges::sort(weapons);
			return weapons;
		}

		std::vector<std::string> registered_weapon_names()
		{
			const auto* slots = game::mp::bg_weaponCompleteDefs.get();
			const auto last = *game::mp::bg_lastParsedWeaponIndex;
			if (last >= slot_count)
			{
				console::warn("Invalid last ID %u for %u slots.\n", last, slot_count);
				return {};
			}

			std::vector<std::string> result(last + 1);
			std::unordered_map<const void*, unsigned int> ids;
			ids.reserve(last);
			for (auto id = 1u; id <= last; ++id)
			{
				if (slots[id].data) ids.emplace(slots[id].data, id);
			}

			// Include overrides so stock names retain their IDs.
			fastfiles::enum_asset_entries(game::ASSET_TYPE_WEAPON, [&](game::XAssetEntry* entry)
			{
				const auto* name = game::DB_GetXAssetName(&entry->asset);
				if (!name || !*name || *name == ',') return;
				if (const auto it = ids.find(entry->asset.header.data); it != ids.end())
				{
					result[it->second] = name;
				}
			}, true);

			return result;
		}

		const char* client_weapon_name(const unsigned int index)
		{
			if (index < weapon_configstring_base + stock_slots)
			{
				return game::mp::CL_GetConfigString(index);
			}
			const auto id = index - weapon_configstring_base;

			const auto* slots = game::mp::bg_weaponCompleteDefs.get();
			if (id >= slot_count || id > *game::mp::bg_lastParsedWeaponIndex || !slots[id].data) return "";
			game::XAsset asset{game::ASSET_TYPE_WEAPON, slots[id]};
			return game::DB_GetXAssetName(&asset);
		}

		bool register_client_weapons(const int local_client)
		{
			const char* value = game::mp::CL_GetConfigString(weapon_count_configstring);
			if (!value || !*value) return true;
			const std::string_view text(value);
			unsigned int count{};
			const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), count);
			if (error != std::errc{} || end != text.data() + text.size()) return false;
			if (count <= stock_slots) return true;

			const auto current_count = game::mp::BG_GetNumWeapons();
			if (count > slot_count || current_count > count || !current_count)
			{
				console::warn("Host advertised %u weapon slots, guest has %u of %u.\n", count, current_count, slot_count);
				return false;
			}
			if (current_count == count) return true;

			// Both peers append sorted mod names after the host-supplied IDs.
			const auto current = registered_weapon_names();
			if (current.size() != current_count) return false;
			const auto less = [](const std::string& a, const std::string& b)
			{
				return _stricmp(a.c_str(), b.c_str()) < 0;
			};
			std::set<std::string, decltype(less)> assigned(less);
			for (auto id = 1u; id < current_count; ++id)
			{
				if (current[id].empty() || !assigned.insert(current[id]).second) return false;
			}

			const auto needed = count - current_count;
			std::vector<std::string> pending;
			pending.reserve(needed);
			for (auto id = current_count; id < stock_slots; ++id)
			{
				const auto* name = game::mp::CL_GetConfigString(weapon_configstring_base + id);
				if (!name || !*name || game::DB_IsXAssetDefault(game::ASSET_TYPE_WEAPON, name) ||
					!assigned.emplace(name).second)
				{
					return false;
				}
				pending.emplace_back(name);
			}

			for (const auto& name : get_mod_weapons())
			{
				if (count == slot_count && pending.size() == needed) break;
				if (!game::DB_IsXAssetDefault(game::ASSET_TYPE_WEAPON, name.c_str()) && assigned.emplace(name).second)
				{
					pending.push_back(name);
				}
			}
			if (pending.size() != needed) return false;

			auto id = current_count;
			for (const auto& name : pending)
			{
				if (id >= stock_slots &&
					game::mp::BG_GetWeaponIndexForName(name.c_str(), nullptr).weaponIdx != id)
				{
					console::warn("Could not assign '%s' to guest ID %u.\n", name.c_str(), id);
					return false;
				}
				game::mp::CG_SetupWeaponConfigString(local_client, id++);
			}
			game::mp::CG_RefreshWeaponHud();
			return true;
		}

		void set_initial_snapshot(const int local_client, const std::byte* snapshot)
		{
			if (!game::SV_Loaded() && !game::virtual_lobby_loaded() && !register_client_weapons(local_client))
			{
				game::Com_Error(game::ERR_DROP, "The host and client weapon lists differ. Load the same mod and client build.");
				return;
			}
			game::mp::CG_SetInitialSnapshot(local_client, snapshot);
		}

		void register_mod_weapons()
		{
			const auto stock_count = *game::mp::bg_lastParsedWeaponIndex;
			const auto weapons = get_mod_weapons();

			for (const auto& name : weapons)
			{
				if (game::DB_IsXAssetDefault(game::ASSET_TYPE_WEAPON, name.c_str()))
				{
					console::warn("Missing weapon definition '%s'.\n", name.c_str());
					continue;
				}

				// Looking up an unknown name allocates an ID.
				if (*game::mp::bg_lastParsedWeaponIndex >= slot_count - 1)
				{
					console::warn("Weapon limit reached at ID %u while processing '%s'.\n", slot_count - 1, name.c_str());
					break;
				}

				if (!game::mp::BG_GetWeaponIndexForName(name.data(), game::mp::G_RegisterWeapon).weaponIdx)
				{
					console::warn("Could not register weapon '%s'.\n", name.data());
				}
			}

			console::info("[Weapon] %zu mod weapons loaded (%u registered, %u added)\n", weapons.size(),
				*game::mp::bg_lastParsedWeaponIndex, *game::mp::bg_lastParsedWeaponIndex - stock_count);
		}

		void g_set_weapon_configstrings_stub()
		{
			if (slot_count == stock_slots || !game::virtual_lobby_loaded())
			{
				register_mod_weapons();
			}
			g_set_weapon_configstrings_hook.invoke<void>();
		}

		void setup_weapon_slots()
		{
			if (!is_call_to(0x524C8_g, game::mp::CL_GetConfigString.get()) ||
				!is_call_to(0x43AE74_g, game::mp::CG_SetInitialSnapshot.get()))
			{
				console::warn("Unknown client weapon setup. Keeping the stock playable range.\n");
				return;
			}

			expand_weapon_slots();
			if (game::environment::is_dedicated()) return;

			utils::hook::call(0x43AE74_g, set_initial_snapshot);
			if (slot_count > stock_slots)
			{
				utils::hook::call(0x524C8_g, client_weapon_name);
			}
		}
	}

	class component final : public generic_component
	{
	public:
		void post_unpack() override
		{
			if (!game::environment::uses_multiplayer_binary())
			{
				return;
			}

			if (!game::environment::is_microsoft_store() && game::is_valid_binary())
			{
				setup_weapon_slots();
			}
			g_set_weapon_configstrings_hook.create(game::mp::G_SetWeaponConfigstrings, g_set_weapon_configstrings_stub);
		}
	};
}

REGISTER_COMPONENT(weapon::component)
