#pragma once

#include <cstdint>
#include <cstring>
#include <string_view>

namespace voice::packets
{
	inline constexpr unsigned int max_frames = 40;

	struct header
	{
		std::uint64_t recipients;
		unsigned int talker;
		unsigned int party;
		unsigned int frames;
	};

	inline bool read_header(const std::string_view data, header& result)
	{
		// Native "v" packets have a 16-byte header followed by byte-sized frames.
		if (data.size() < 16)
		{
			return false;
		}

		std::uint64_t recipients{};
		std::uint32_t flags{};
		std::memcpy(&recipients, data.data(), sizeof(recipients));
		std::memcpy(&flags, data.data() + 8, sizeof(flags));
		const auto talker = flags & 0x3F;
		const auto count = (flags >> 6) & 0x3F;
		const auto party = (flags >> 12) & 3;

		if (talker >= 48 || party >= 3 || count == 0 || count > max_frames)
		{
			return false;
		}

		result = {recipients & 0xFFFFFFFFFFFFULL, talker, party, count};
		return true;
	}

	inline bool valid_frames(const std::string_view data, const unsigned int frames)
	{
		auto offset = std::size_t{16};
		for (auto i = 0u; i < frames; ++i)
		{
			if (offset >= data.size())
			{
				return false;
			}

			const auto size = static_cast<unsigned char>(data[offset++]);
			if (size == 0 || size == 255 || size > data.size() - offset)
			{
				return false;
			}

			offset += size;
		}

		return offset == data.size();
	}

	inline bool read_voice(const std::string_view data, header& result)
	{
		header parsed{};
		if (!read_header(data, parsed) || !valid_frames(data, parsed.frames))
		{
			return false;
		}

		result = parsed;
		return true;
	}

	inline bool is_party_relay_payload(const std::string_view data)
	{
		// Native party senders write a NUL-terminated command before any binary fields.
		const auto end = data.find('\0');
		if (end == std::string_view::npos)
		{
			return false;
		}

		auto command = data.substr(0, end);
		if (command == "ug_my_groups" || command == "ug_groups_confirmed")
		{
			return true;
		}

		if (command.empty() || command.front() < '0' || command.front() > '2')
		{
			return false;
		}

		command.remove_prefix(1);
		return command == "makehosttest" || command == "migrateto"
			|| command == "nominee" || command.starts_with("nomigrate ");
	}
}
