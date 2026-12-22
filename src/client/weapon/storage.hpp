#pragma once

namespace game::mp
{
	struct playerState_s;
}

namespace weapon
{
	inline constexpr unsigned int stock_slots = 826;
	// MSG_WriteWeapon and MSG_ReadWeapon encode the ID in 10 bits.
	inline constexpr unsigned int expanded_slots = 1u << 10;
	inline constexpr unsigned int stock_configstrings = 7010;
	inline constexpr unsigned int configstring_count = stock_configstrings + (expanded_slots - stock_slots);

	const char* registered_weapon_name(unsigned int id);
	bool check_call(std::uint32_t site, const void* target);
	bool check_animation_clips();
	bool alternate_mode(const game::mp::playerState_s* ps);
	bool expand_storage(bool dedicated);
	void set_obituary_weapon_count(unsigned int count);
}
