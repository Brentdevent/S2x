#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace voice::roster
{
	struct request
	{
		unsigned int party{};
		std::uint64_t session{};
		std::uint64_t challenge{};
		std::uint64_t requester{};
	};

	struct member
	{
		unsigned int index{};
		unsigned int local_net_id{};
		bool host_peer{};
		std::uint32_t ip{};
		std::uint16_t port{};
		std::uint64_t xuid{};
	};

	inline constexpr std::size_t request_size = 26;
	inline constexpr std::size_t member_size = 17;

	inline bool is_unicast_ip(const std::uint32_t ip)
	{
		std::array<unsigned char, 4> bytes{};
		std::memcpy(bytes.data(), &ip, sizeof(ip));
		return bytes[0] != 0 && bytes[0] < 224;
	}

	inline bool is_allowed_peer_ip(const std::uint32_t ip, const std::uint32_t host_ip)
	{
		unsigned char peer_prefix{}, host_prefix{};
		std::memcpy(&peer_prefix, &ip, 1);
		std::memcpy(&host_prefix, &host_ip, 1);
		return is_unicast_ip(ip) && (peer_prefix != 127 || host_prefix == 127);
	}

	struct permission
	{
		std::uint64_t session{};
		std::uint32_t host_ip{};
		std::uint16_t host_port{};
		bool enabled{};
		std::chrono::steady_clock::time_point expires{};

		bool allows(const std::uint64_t current_session, const std::uint32_t current_ip,
			const std::uint16_t current_port, const std::chrono::steady_clock::time_point now) const
		{
			return enabled && session == current_session && host_ip == current_ip
				&& host_port == current_port && now < expires;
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
		data[0] = 2; // Version 2 adds a disabled response (zero members). Native voice is unchanged.
		data[1] = static_cast<char>(value.party);
		std::memcpy(data.data() + 2, &value.session, 8);
		std::memcpy(data.data() + 10, &value.challenge, 8);
		std::memcpy(data.data() + 18, &value.requester, 8);
		return data;
	}

	inline bool read_request(const std::string_view data, request& result)
	{
		if (data.size() != request_size || data[0] != 2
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

	inline std::string write_response(const request& value, const std::vector<member>& members)
	{
		auto data = write_request(value);
		data.push_back(static_cast<char>(members.size()));
		for (const auto& entry : members)
		{
			const auto offset = data.size();
			data.resize(offset + member_size);
			auto* output = data.data() + offset;
			output[0] = static_cast<char>(entry.index);
			output[1] = static_cast<char>(entry.local_net_id);
			output[2] = entry.host_peer;
			std::memcpy(output + 3, &entry.ip, 4);
			std::memcpy(output + 7, &entry.port, 2);
			std::memcpy(output + 9, &entry.xuid, 8);
		}
		return data;
	}

	inline bool read_response(const std::string_view data, request& result, std::vector<member>& members)
	{
		if (data.size() <= request_size || !read_request(data.substr(0, request_size), result))
		{
			return false;
		}

		const auto count = static_cast<unsigned char>(data[request_size]);
		if (count > 48 || data.size() != request_size + 1 + count * member_size)
		{
			return false;
		}

		std::array<bool, 48> seen{};
		std::vector<member> parsed;
		for (auto i = 0u; i < count; ++i)
		{
			const auto* input = data.data() + request_size + 1 + i * member_size;
			member entry{};
			entry.index = static_cast<unsigned char>(input[0]);
			entry.local_net_id = static_cast<unsigned char>(input[1]);
			const auto host_peer = static_cast<unsigned char>(input[2]);
			if (entry.index >= 48 || seen[entry.index] || entry.local_net_id > 2 || host_peer > 1)
			{
				return false;
			}

			seen[entry.index] = true;
			entry.host_peer = host_peer != 0;
			std::memcpy(&entry.ip, input + 3, 4);
			std::memcpy(&entry.port, input + 7, 2);
			std::memcpy(&entry.xuid, input + 9, 8);
			if (!entry.xuid || (entry.host_peer ? entry.ip || entry.port
				: !is_unicast_ip(entry.ip) || !entry.port))
			{
				return false;
			}

			parsed.push_back(entry);
		}
		members = std::move(parsed);
		return true;
	}
}
