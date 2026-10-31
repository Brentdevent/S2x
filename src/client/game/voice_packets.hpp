#pragma once

#include <cstdint>
#include <cstring>
#include <string_view>

namespace voice::packets
{
	struct header
	{
		std::uint64_t recipients;
		unsigned int talker;
		unsigned int party;
	};

	inline bool read_voice(const std::string_view data, header& result)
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

		if (talker >= 48 || party >= 3 || count == 0 || count > 40)
		{
			return false;
		}

		auto offset = std::size_t{16};

		for (auto i = 0u; i < count; ++i)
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

		if (offset != data.size())
		{
			return false;
		}

		result = {recipients & 0xFFFFFFFFFFFFULL, talker, party};
		return true;
	}
}
