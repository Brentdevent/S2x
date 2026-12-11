#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "game/game.hpp"

#include "console/console.hpp"
#include "command.hpp"
#include "fastfiles.hpp"
#include "scheduler.hpp"
#include "weapon.hpp"

#include <charconv>

#include <utils/cryptography.hpp>
#include <utils/hook.hpp>
#include <utils/nt.hpp>
#include <utils/string.hpp>

namespace weapon
{
	namespace
	{
		utils::hook::detour g_set_weapon_configstrings_hook;
		utils::hook::detour client_connect_hook;

		constexpr unsigned int stock_slots = 826;
		constexpr unsigned int weapon_configstring_base = 0x13C9;
		constexpr unsigned int weapon_count_configstring = 0x1B1F;
		unsigned int local_weapon_capacity = stock_slots;
		std::string server_weapon_names;
		std::string client_weapon_names;

		// Keep bg_weaponCompleteDefs at its original address. Moving the globals
		// immediately after it frees 134 slots.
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

		constexpr std::uint32_t stock_icons = 0x8AFCBC8;
		constexpr std::uint32_t stock_names = 0x8AFE6D8;
		constexpr std::uint32_t icon_indices[] = {0x038616, 0x04E574};
		constexpr std::uint32_t name_indices[] = {0x047F28, 0x048B9A, 0x048BB1, 0x04E58A, 0x04E59B, 0x3582D8};
		constexpr std::uint32_t icons_relative = 0x32EF64;

		// Configstrings 0x13C9 through 0x1702 are reserved for weapons,
		// including the unused ID zero.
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

		bool check_call(const std::uint32_t site, const void* target)
		{
			auto* const code = reinterpret_cast<std::uint8_t*>(game::relocate(site));
			if (*code == 0xE8 && utils::hook::follow_branch(code) == target)
			{
				return true;
			}

			console::warn("Unexpected weapon call at 0x%X. Keeping stock slots.\n", site);
			return false;
		}

		bool check_operand(const std::uint32_t operand, const std::uint32_t expected)
		{
			const auto value = read_operand(operand);
			if (value == expected)
			{
				return true;
			}

			console::warn("Weapon operand at 0x%X is 0x%X, expected 0x%X. Keeping stock slots.\n",
				operand, value, expected);
			return false;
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

		void set_obituary_weapon_count(const unsigned int count)
		{
			const auto limit = count > stock_slots ? local_weapon_capacity : stock_slots;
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

		bool matches_layout(const std::uint32_t globals_rva)
		{
			for (const auto site : configstring_count_calls)
			{
				if (!check_call(site, game::mp::BG_GetNumWeapons.get()))
				{
					return false;
				}
			}

			for (const auto operand : icon_indices)
			{
				if (!check_operand(operand, stock_icons))
				{
					return false;
				}
			}

			for (const auto operand : name_indices)
			{
				if (!check_operand(operand, stock_names))
				{
					return false;
				}
			}

			if (!check_operand(icons_relative, stock_icons - (icons_relative + 4)) ||
				!check_operand(reset_bytes_operand, stock_slots * sizeof(game::XAssetHeader)) ||
				!check_operand(indexed_depth_operand, globals_rva + depth_offset))
			{
				return false;
			}

			for (const auto& ref : relative_members)
			{
				if (!check_operand(ref.operand_rva, displacement(ref, globals_rva)))
				{
					return false;
				}
			}

			return true;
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

		void expand_weapon_slots(const std::uint32_t globals_rva)
		{
			auto* const storage = allocate_storage();
			if (!storage)
			{
				console::warn("Could not reserve storage for weapon globals. Keeping %u slots.\n", stock_slots);
				return;
			}

			auto* const previous_globals = reinterpret_cast<void*>(game::relocate(globals_rva));
			std::memcpy(&storage->globals, previous_globals, sizeof(storage->globals));
			std::memcpy(storage->hud_icons.data(), reinterpret_cast<const void*>(game::relocate(stock_icons)),
				stock_slots * sizeof(void*));
			std::memcpy(storage->display_names.data(), reinterpret_cast<const void*>(game::relocate(stock_names)),
				stock_slots * sizeof(void*));

			const auto icons_rva = static_cast<std::uint32_t>(game::derelocate(storage->hud_icons.data()));
			const auto names_rva = static_cast<std::uint32_t>(game::derelocate(storage->display_names.data()));
			for (const auto ref : icon_indices)
			{
				utils::hook::set(game::relocate(ref), icons_rva);
			}

			for (const auto ref : name_indices)
			{
				utils::hook::set(game::relocate(ref), names_rva);
			}

			utils::hook::set(game::relocate(icons_relative), icons_rva - (icons_relative + 4));

			for (const auto site : configstring_count_calls)
			{
				utils::hook::call(game::relocate(site), configstring_weapon_count);
			}

			const auto new_rva = static_cast<std::uint32_t>(game::derelocate(&storage->globals));
			for (const auto& ref : relative_members)
			{
				utils::hook::set(game::relocate(ref.operand_rva), displacement(ref, new_rva));
			}

			utils::hook::set(game::relocate(indexed_depth_operand), new_rva + depth_offset);
			utils::hook::set<std::uint32_t>(game::relocate(reset_bytes_operand), expanded_slots * sizeof(game::XAssetHeader));

			std::memset(previous_globals, 0, sizeof(storage->globals));
			local_weapon_capacity = expanded_slots;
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

		const char* registered_weapon_name(const unsigned int id)
		{
			if (id >= local_weapon_capacity || id > *game::mp::bg_lastParsedWeaponIndex)
			{
				return "";
			}

			const auto def = game::mp::bg_weaponCompleteDefs.get()[id];
			if (!def.data)
			{
				return "";
			}

			game::XAsset asset{game::ASSET_TYPE_WEAPON, def};
			const auto* name = game::DB_GetXAssetName(&asset);
			return name && *name != ',' ? name : "";
		}

		const char* client_weapon_name(const unsigned int index)
		{
			if (index < weapon_configstring_base + stock_slots)
			{
				return game::mp::CL_GetConfigString(index);
			}

			return registered_weapon_name(index - weapon_configstring_base);
		}

		std::string overflow_weapon_names(const unsigned int count)
		{
			std::string names;
			for (auto id = stock_slots; id < count; ++id)
			{
				const auto* name = registered_weapon_name(id);
				if (!*name)
				{
					return {};
				}

				names.append(name);
				names.push_back('\0');
			}

			return utils::string::to_lower(std::move(names));
		}

		std::string weapon_names_hash(const std::string& names)
		{
			return utils::string::to_lower(utils::cryptography::sha256::compute(names, true));
		}

		// Reliable commands have 1024 bytes, including the command and its terminating NUL.
		constexpr size_t names_per_chunk = 720;
		constexpr size_t max_weapon_names_size = (expanded_slots - stock_slots) * 1024;
		constexpr char weapon_names_command[] = "$s2x_weapons";

		void send_weapon_names(game::mp::client_t* client)
		{
			for (size_t offset = 0; offset < server_weapon_names.size(); offset += names_per_chunk)
			{
				const auto data = utils::cryptography::base64::encode(server_weapon_names.substr(offset, names_per_chunk));
				game::SV_SendServerCommand(client, game::SV_CMD_RELIABLE, "%s %zu %s", weapon_names_command, offset, data.c_str());
			}
		}

		void send_client_game_state(game::mp::client_t* client)
		{
			game::mp::SV_SendClientGameState(client);
			send_weapon_names(client);
		}

		void set_weapon_count_configstring(const unsigned int index, const char* value)
		{
			const auto count = game::mp::BG_GetNumWeapons();
			if (count <= stock_slots)
			{
				server_weapon_names.clear();
				game::mp::SV_SetConfigstring(index, value);
				return;
			}

			auto names = overflow_weapon_names(count);
			if (names != server_weapon_names)
			{
				server_weapon_names = std::move(names);
				send_weapon_names(nullptr);
			}

			const auto roster = std::string(value) + ":" + weapon_names_hash(server_weapon_names);
			game::mp::SV_SetConfigstring(index, roster.c_str());
		}

		constexpr char weapon_capacity_key[] = "s2x_weaponSlots";

		void register_weapon_capacity()
		{
			const auto flags = static_cast<game::DvarFlags>(game::DVAR_FLAG_USERINFO | game::DVAR_FLAG_WRITE);
			game::Dvar_RegisterInt(weapon_capacity_key, local_weapon_capacity, local_weapon_capacity,
				local_weapon_capacity, flags);
		}

		bool supports_weapon_count(const game::mp::client_t& client, const unsigned int count)
		{
			if (client.testClient || client.remoteAddress.type == game::NA_BOT || client.remoteAddress.type == game::NA_LOOPBACK)
			{
				return true;
			}

			const std::string_view value = game::mp::Info_ValueForKey(client.userinfo, weapon_capacity_key);
			const auto* limit = value.data() + value.size();
			unsigned int client_weapon_capacity{};
			const auto [end, error] = std::from_chars(value.data(), limit, client_weapon_capacity);
			return error == std::errc{} && end == limit && client_weapon_capacity >= count;
		}

		const char* client_connect(const char client_num, const int script_pers_id)
		{
			const auto count = game::mp::BG_GetNumWeapons();
			if (count > stock_slots && !supports_weapon_count((*game::mp::svs_clients)[client_num], count))
			{
				return "This mod requires an S2x client with extended weapon slots.";
			}

			return client_connect_hook.invoke<const char*>(client_num, script_pers_id);
		}

		bool append_client_weapons(const int local_client, const unsigned int current_count,
			const unsigned int host_weapon_count, const std::vector<std::string>& names)
		{
			if (names.size() != host_weapon_count - stock_slots)
			{
				return false;
			}

			std::unordered_set<std::string> assigned;
			for (auto id = 1u; id < host_weapon_count; ++id)
			{
				const char* name;
				if (id >= stock_slots)
				{
					name = names[id - stock_slots].c_str();
					if (id < current_count && _stricmp(registered_weapon_name(id), name) != 0)
					{
						return false;
					}
				}
				else if (id < current_count)
				{
					name = registered_weapon_name(id);
				}
				else
				{
					name = game::mp::CL_GetConfigString(weapon_configstring_base + id);
				}

				if (!name || !*name || *name == ',' || !assigned.emplace(utils::string::to_lower(name)).second ||
					(id >= current_count && game::DB_IsXAssetDefault(game::ASSET_TYPE_WEAPON, name)))
				{
					return false;
				}
			}

			for (auto id = current_count; id < host_weapon_count; ++id)
			{
				if (id >= stock_slots)
				{
					const auto* name = names[id - stock_slots].c_str();
					if (game::mp::BG_GetWeaponIndexForName(name, nullptr).weaponIdx != id)
					{
						console::warn("Could not assign '%s' to guest ID %u.\n", name, id);
						return false;
					}
				}

				game::mp::CG_SetupWeaponConfigString(local_client, id);
			}

			return game::mp::BG_GetNumWeapons() == host_weapon_count;
		}

		bool register_client_weapons(const int local_client)
		{
			const auto* value = game::mp::CL_GetConfigString(weapon_count_configstring);
			if (!value || !*value)
			{
				set_obituary_weapon_count(stock_slots);
				return true;
			}

			const std::string_view text(value);
			const auto* limit = text.data() + text.size();
			unsigned int host_weapon_count{};
			const auto [end, error] = std::from_chars(text.data(), limit, host_weapon_count);
			if (error != std::errc{})
			{
				return false;
			}

			if (host_weapon_count <= stock_slots)
			{
				set_obituary_weapon_count(stock_slots);
				return end == limit;
			}

			if (end == limit || *end != ':')
			{
				return false;
			}

			const std::string_view host_hash(end + 1, limit);
			if (host_hash.size() != 64)
			{
				return false;
			}

			const auto current_count = game::mp::BG_GetNumWeapons();
			if (!current_count || current_count > host_weapon_count || host_weapon_count > local_weapon_capacity)
			{
				return false;
			}

			if (client_weapon_names.empty() || client_weapon_names.back() != '\0' ||
				weapon_names_hash(client_weapon_names) != host_hash)
			{
				return false;
			}

			const auto names = utils::string::split(client_weapon_names, '\0');
			if (!append_client_weapons(local_client, current_count, host_weapon_count, names))
			{
				return false;
			}

			if (current_count < host_weapon_count)
			{
				game::mp::CG_RefreshWeaponHud();
			}

			set_obituary_weapon_count(host_weapon_count);
			return true;
		}

		bool check_client_weapons(const int local_client)
		{
			if (game::SV_Loaded())
			{
				return true;
			}

			if (game::virtual_lobby_loaded())
			{
				set_obituary_weapon_count(stock_slots);
				return true;
			}

			if (!register_client_weapons(local_client))
			{
				game::Com_Error(game::ERR_DROP, "The host and client weapon lists differ. Load the same mod and client build.");
				return false;
			}

			return true;
		}

		void execute_initial_server_commands(const int local_client, const int sequence)
		{
			game::mp::CG_ExecuteNewServerCommands(local_client, sequence);
			check_client_weapons(local_client);
		}

		int unavailable_weapon_definition(const game::XAssetType type, const char* name)
		{
			if (*game::mp::bg_lastParsedWeaponIndex >= local_weapon_capacity - 1)
			{
				console::warn("Weapon limit reached at ID %u for '%s'.\n", local_weapon_capacity - 1, name);
				return 1;
			}

			return game::DB_IsXAssetDefault(type, name);
		}

		void register_mod_weapons()
		{
			const auto stock_count = *game::mp::bg_lastParsedWeaponIndex;
			const auto weapons = get_mod_weapons();

			for (const auto& name : weapons)
			{
				if (*game::mp::bg_lastParsedWeaponIndex >= local_weapon_capacity - 1)
				{
					console::warn("Weapon limit reached at ID %u for '%s'.\n", local_weapon_capacity - 1, name.c_str());
					break;
				}

				if (game::DB_IsXAssetDefault(game::ASSET_TYPE_WEAPON, name.c_str()))
				{
					console::warn("Missing weapon definition '%s'.\n", name.c_str());
					continue;
				}

				game::mp::BG_GetWeaponIndexForName(name.data(), game::mp::G_RegisterWeapon);
			}

			console::info("[Weapon] %zu mod weapons loaded (%u registered, %u added)\n", weapons.size(),
				*game::mp::bg_lastParsedWeaponIndex, *game::mp::bg_lastParsedWeaponIndex - stock_count);
		}

		void g_set_weapon_configstrings_stub()
		{
			if (local_weapon_capacity == stock_slots || !game::virtual_lobby_loaded())
			{
				register_mod_weapons();
			}

			set_obituary_weapon_count(game::mp::BG_GetNumWeapons());
			g_set_weapon_configstrings_hook.invoke<void>();
		}

		bool can_expand_weapon_slots(const bool dedicated, const std::uint32_t globals_rva)
		{
			if (!matches_layout(globals_rva) || !check_obituary_operands(dedicated) ||
				!check_call(0x55C78B, game::mp::SV_SetConfigstring.get()) ||
				!check_call(0xF3D09, game::mp::ClientConnect.get()) ||
				!check_call(0xF450F, game::mp::SV_SendClientGameState.get()))
			{
				return false;
			}

			return dedicated || (check_call(0x524C8, game::mp::CL_GetConfigString.get()) &&
				check_call(0x43BB94, game::mp::CG_ExecuteNewServerCommands.get()));
		}

		void setup_weapon_slots()
		{
			if (!check_call(0x3B7084, game::DB_IsXAssetDefault.get()))
			{
				return;
			}

			const auto dedicated = game::environment::is_dedicated();
			const auto defs_rva = static_cast<std::uint32_t>(game::derelocate(game::mp::bg_weaponCompleteDefs.get()));
			const auto globals_rva = static_cast<std::uint32_t>(defs_rva + stock_slots * sizeof(game::XAssetHeader));
			const auto expand = can_expand_weapon_slots(dedicated, globals_rva);

			utils::hook::call(0x3B7084_g, unavailable_weapon_definition);
			fastfiles::reallocate_weapon_pool();

			if (!expand)
			{
				return;
			}

			expand_weapon_slots(globals_rva);
			if (local_weapon_capacity == stock_slots)
			{
				return;
			}

			utils::hook::call(0x55C78B_g, set_weapon_count_configstring);
			client_connect_hook.create(game::mp::ClientConnect, client_connect);
			utils::hook::call(0xF450F_g, send_client_game_state);

			if (!dedicated)
			{
				utils::hook::call(0x43BB94_g, execute_initial_server_commands);
				utils::hook::call(0x524C8_g, client_weapon_name);
				scheduler::once(register_weapon_capacity, scheduler::main);
			}
		}
	}

	bool receive_weapon_names(const command::params& args)
	{
		if (!args.size() || std::string_view(args[0]) != weapon_names_command)
		{
			return false;
		}

		if (args.size() != 3 || local_weapon_capacity == stock_slots || game::SV_Loaded())
		{
			return true;
		}

		const std::string_view position(args[1]);
		size_t offset{};
		const auto* limit = position.data() + position.size();
		const auto [end, error] = std::from_chars(position.data(), limit, offset);
		if (error != std::errc{} || end != limit ||
			(offset && offset != client_weapon_names.size()) || std::strlen(args[2]) > names_per_chunk * 4 / 3)
		{
			client_weapon_names.clear();
			return true;
		}

		const auto chunk = utils::cryptography::base64::decode(args[2]);
		if (chunk.empty() || chunk.size() > names_per_chunk || offset + chunk.size() > max_weapon_names_size)
		{
			client_weapon_names.clear();
			return true;
		}

		client_weapon_names.resize(offset);
		client_weapon_names.append(chunk);
		return true;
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

			setup_weapon_slots();
			g_set_weapon_configstrings_hook.create(game::mp::G_SetWeaponConfigstrings, g_set_weapon_configstrings_stub);
		}
	};
}

REGISTER_COMPONENT(weapon::component)
