#pragma once

#include "game/game.hpp"
#include "party_session.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace party
{
	struct join_admission
	{
		bool friend_join{};
		std::uint32_t discord_token{};
		std::uint64_t expires{};

		bool use_presence() const;
	};

	struct internal_connect_request
	{
		std::uint64_t attempt_id{};
		session::descriptor session{};
		std::string map_name{};
		std::string gametype{};
		join_admission admission{};
		bool custom_invite{};
		bool follow_party{};
	};

	game::netadr_s& get_target();
	bool is_connection_attempt_current(std::uint64_t attempt_id);
	std::uint64_t get_connection_attempt_id();
	std::shared_ptr<const std::uint64_t> track_connection_attempt();
	bool has_pending_connection();
	void cancel_pending_connection();
	void queue_connect(std::string address);
	void rejoin_for_map_rotation(const game::netadr_s& host, session::kind kind, const std::string& session_id,
		const std::string& map, const join_admission& admission);
	void queue_session_join(std::string address, std::string session_id, std::uint64_t expires,
		bool friend_join = false, std::uint32_t discord_token = 0, bool follow_party = false);
	std::string get_current_session_id(int party_type = 0);
	bool has_session(std::string_view session_id);
	game::PartyData* get_hosted_custom_lobby();
	game::PartyData* get_invite_connect_info(session::connect_info& info);
	void execute_internal_connect(const internal_connect_request& request);

	bool resolve_map_index(const std::string& map_name, int& map_index);
	bool validate_gametype(const std::string& gametype);
	bool set_match_rules_gametype(const std::string& gametype);
	void apply_map_settings(const std::string& map_name, const std::string& gametype, int map_index);
	std::string loaded_map_name();
	std::string loaded_gametype();
	bool server_running();

	struct dedicated_server_status
	{
		std::string hostname;
		std::string map_name;
		std::string gametype;
		int players{};
		int max_players{};
		int bots{};
		bool match_running{};
	};

	dedicated_server_status get_dedicated_server_status();

	int get_connected_client_count();
	int get_available_match_slots();
}
