#pragma once

#include "game/game.hpp"
#include "party_session.hpp"

#include <cstdint>
#include <string>
#include <string_view>

namespace party
{
	struct internal_connect_request
	{
		std::uint64_t attempt_id{};
		session::descriptor session{};
		std::string map_name{};
		std::string gametype{};
		bool friend_join{};
		std::uint32_t discord_token{};
		bool custom_invite{};
		bool follow_party{};
	};

	game::netadr_s& get_target();
	bool is_connection_attempt_current(std::uint64_t attempt_id);
	std::uint64_t get_connection_attempt_id();
	void cancel_pending_connection();
	void queue_connect(std::string address);
	void rejoin_for_map_rotation(const game::netadr_s& host, const std::string& session_id, const std::string& map);
	void queue_session_join(std::string address, std::string session_id, std::uint64_t expires,
		bool friend_join = false, std::uint32_t discord_token = 0, bool follow_party = false);
	std::string get_current_session_id(int party_type = 0);
	bool has_session(std::string_view session_id);
	game::PartyData* get_invite_connect_info(session::connect_info& info);
	void execute_internal_connect(const internal_connect_request& request);

	bool resolve_map_index(const std::string& map_name, int& map_index);
	bool validate_gametype(const std::string& gametype);
	bool set_match_rules_gametype(const std::string& gametype);
	void apply_map_settings(const std::string& map_name, const std::string& gametype, int map_index);
	std::string loaded_map_name();
	std::string loaded_gametype();
	bool server_running();

	int get_connected_client_count();
	int get_available_match_slots();
}
