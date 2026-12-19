#pragma once

#include "party_session.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace dedicated_party
{
	// A hosted dedicated lobby retains its frontend owner as a party/session
	// member, but that owner never becomes a gameplay client.
	constexpr int get_member_capacity(const int player_capacity)
	{
		return player_capacity + 1;
	}

	// Keep the owner beyond every gameplay index, including when a server changes
	// its configured limit between maps. Native sessions must include this index.
	int get_host_member_index();
	int get_session_capacity();
	// Applied human limit, or -1 before the dedicated lobby exists.
	int get_max_players();

	struct dedicated_match_t
	{
		std::string map_name{};
		std::string gametype{};
	};

	struct lobby_member
	{
		int index{};
		// Session member index, which the game also uses as the gameplay client slot.
		int slot{};
		std::uint64_t xuid{};
		std::string name{};
		std::string address{};
		bool joining{};
	};

	struct lobby_status
	{
		std::string map_name{};
		std::string gametype{};
		std::vector<lobby_member> members{};
	};

	void start();
	bool is_active();
	// Set only while the dedicated lobby waits between matches.
	std::optional<lobby_status> get_lobby_status();
	std::optional<lobby_status> get_hq_status();
	bool kick_lobby_member(int index, const std::string& reason);
	std::string get_current_gametype();
	bool set_rotation(std::vector<dedicated_match_t> rotation);
	bool rotate();
	bool set_next_match(const std::string& map_name, const std::string& gametype);
	bool get_connect_info(party::session::connect_info& info);
}
