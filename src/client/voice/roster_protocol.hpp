#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>

namespace voice::roster
{
	struct request
	{
		unsigned int party{};
		std::uint64_t session{};
		std::uint64_t challenge{};
		std::uint64_t requester{};

		bool operator==(const request&) const = default;
	};

	struct host_member
	{
		unsigned int index{};
		unsigned int local_net_id{};
		std::uint64_t xuid{};
	};

	struct policy
	{
		bool enabled{};
		std::optional<host_member> guest;
	};

	inline constexpr char protocol_version = 1;
	inline constexpr std::size_t request_size = 26;
	inline constexpr std::size_t member_size = 10;

	struct permission
	{
		std::uint64_t session{};
		std::uint64_t host_xuid{};
		std::uint32_t host_ip{};
		std::uint16_t host_port{};
		bool enabled{};
		std::chrono::steady_clock::time_point expires{};

		bool allows(const std::uint64_t current_session, const std::uint64_t current_host,
			const std::uint32_t current_ip, const std::uint16_t current_port,
			const std::chrono::steady_clock::time_point now) const
		{
			return enabled && session == current_session && host_xuid == current_host
				&& host_ip == current_ip && host_port == current_port && now < expires;
		}
	};

	class reply_limiter
	{
	public:
		bool allow(const std::uint32_t ip, const std::uint16_t port,
			const std::chrono::steady_clock::time_point now)
		{
			// Key by physical endpoint, so split-screen identities share one limit.
			for (const auto& entry : entries_)
			{
				if (entry.expires > now && entry.ip == ip && entry.port == port)
				{
					return false;
				}
			}

			for (auto& entry : entries_)
			{
				if (entry.expires <= now)
				{
					entry = {ip, port, now + std::chrono::seconds{1}};
					return true;
				}
			}

			return false;
		}

	private:
		struct peer
		{
			std::uint32_t ip{};
			std::uint16_t port{};
			std::chrono::steady_clock::time_point expires{};
		};

		std::array<peer, 48> entries_{};
	};

	inline std::string write_request(const request& value)
	{
		std::string data(request_size, '\0');
		data[0] = protocol_version;
		data[1] = static_cast<char>(value.party);
		std::memcpy(data.data() + 2, &value.session, 8);
		std::memcpy(data.data() + 10, &value.challenge, 8);
		std::memcpy(data.data() + 18, &value.requester, 8);
		return data;
	}

	inline bool read_request(const std::string_view data, request& result)
	{
		if (data.size() != request_size || data[0] != protocol_version
			|| static_cast<unsigned char>(data[1]) >= 3)
		{
			return false;
		}

		result.party = static_cast<unsigned char>(data[1]);
		std::memcpy(&result.session, data.data() + 2, 8);
		std::memcpy(&result.challenge, data.data() + 10, 8);
		std::memcpy(&result.requester, data.data() + 18, 8);
		return result.challenge && result.requester;
	}

	inline std::string write_response(const request& value, const policy& response)
	{
		auto data = write_request(value);
		data.push_back(response.enabled);

		if (response.guest)
		{
			const auto& guest = *response.guest;
			data.push_back(static_cast<char>(guest.index));
			data.push_back(static_cast<char>(guest.local_net_id));
			data.append(reinterpret_cast<const char*>(&guest.xuid), sizeof(guest.xuid));
		}

		return data;
	}

	inline bool read_response(const std::string_view data, request& result, policy& response)
	{
		constexpr auto policy_size = request_size + 1;
		const auto has_guest = data.size() == policy_size + member_size;
		if ((data.size() != policy_size && !has_guest)
			|| !read_request(data.substr(0, request_size), result))
		{
			return false;
		}

		const auto enabled = static_cast<unsigned char>(data[request_size]);
		if (enabled > 1 || (enabled == 0 && has_guest))
		{
			return false;
		}

		policy parsed{enabled != 0, std::nullopt};
		if (has_guest)
		{
			host_member guest{};
			guest.index = static_cast<unsigned char>(data[policy_size]);
			guest.local_net_id = static_cast<unsigned char>(data[policy_size + 1]);
			std::memcpy(&guest.xuid, data.data() + policy_size + 2, sizeof(guest.xuid));

			if (guest.index >= 48 || guest.local_net_id > 2 || !guest.xuid)
			{
				return false;
			}

			parsed.guest = guest;
		}

		response = parsed;
		return true;
	}
}
