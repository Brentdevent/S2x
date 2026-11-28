#include <std_include.hpp>
#include "content_query.hpp"

#include "game/content.hpp"
#include "game/packet_routing.hpp"
#include "network.hpp"

#include <utils/cryptography.hpp>
#include <utils/download.hpp>
#include <utils/finally.hpp>
#include <utils/string.hpp>

#include <random>

namespace content_query
{
	namespace
	{
		constexpr std::string_view request_prefix = "\xFF\xFF\xFF\xFFs2x_getManifest\n";
		constexpr std::string_view reply_prefix = "\xFF\xFF\xFF\xFFs2x_manifest\n";
		constexpr std::size_t page_size = 1024;
		constexpr std::size_t batch_size = 8;

		struct page_header
		{
			std::array<char, 64> hash;
			std::array<std::uint32_t, 2> challenge;
			std::uint32_t index; // Network byte order.
			std::uint32_t size; // Total manifest size in network byte order, zero in requests.
		};

		static_assert(sizeof(page_header) == 80);
		static_assert(request_prefix.size() + sizeof(page_header) + page_size <= network::routing::max_payload_size);
		static_assert(reply_prefix.size() <= request_prefix.size());

		bool accept_page(std::string_view packet, const page_header& request, const std::size_t first,
			const std::span<bool> received, std::string& data)
		{
			if (!packet.starts_with(reply_prefix) || packet.size() < reply_prefix.size() + sizeof(page_header))
			{
				return false;
			}

			packet.remove_prefix(reply_prefix.size());
			page_header reply;
			std::memcpy(&reply, packet.data(), sizeof(reply));
			packet.remove_prefix(sizeof(reply));
			const auto index = ntohl(reply.index);
			if (reply.challenge != request.challenge || reply.hash != request.hash || index < first
				|| index - first >= received.size() || received[index - first])
			{
				return false;
			}

			const std::size_t size = ntohl(reply.size);
			const auto offset = index * page_size;
			if (!size)
			{
				throw utils::download::unavailable("The game server no longer offers the required content. Try joining again.");
			}

			if (size > content::max_manifest_size || (!data.empty() && data.size() != size) || offset >= size
				|| packet.size() != std::min(page_size, size - offset))
			{
				throw std::runtime_error("The game server sent an invalid content manifest.");
			}

			data.resize(size);
			packet.copy(data.data() + offset, packet.size());
			received[index - first] = true;
			return true;
		}
	}

	void serve(const std::function<std::shared_ptr<const std::string>(const std::string&)>& find_manifest)
	{
		network::on("s2x_getManifest", [find_manifest](const game::netadr_s& from, const std::string_view& query)
		{
			// Pad requests to one page so a reply never exceeds the incoming datagram.
			if (query.size() != sizeof(page_header) + page_size)
			{
				return;
			}

			page_header header;
			std::memcpy(&header, query.data(), sizeof(header));
			const std::string hash(header.hash.begin(), header.hash.end());
			const auto offset = ntohl(header.index) * page_size;
			if (header.size || !content::valid_hash(hash) || offset >= content::max_manifest_size)
			{
				return;
			}

			const auto manifest = find_manifest(hash);
			std::string reply(sizeof(header), '\0');
			if (manifest && manifest->size() <= content::max_manifest_size && offset < manifest->size())
			{
				header.size = htonl(static_cast<std::uint32_t>(manifest->size()));
				reply.append(*manifest, offset, page_size);
			}

			std::memcpy(reply.data(), &header, sizeof(header));
			network::send(from, "s2x_manifest", reply, '\n');
		});
	}

	std::string fetch(const game::netadr_s& host, const std::string& hash, const std::atomic_bool& cancelled)
	{
		// A connected worker socket only receives replies from this game endpoint.
		const auto sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (sock == INVALID_SOCKET)
		{
			throw std::runtime_error("Could not open the content manifest query socket.");
		}

		const auto close = utils::finally([&] { closesocket(sock); });
		sockaddr_in peer{};
		peer.sin_family = AF_INET;
		peer.sin_addr.s_addr = host.addr;
		peer.sin_port = host.port;
		const DWORD timeout = 50;
		if (connect(sock, reinterpret_cast<const sockaddr*>(&peer), sizeof(peer)) == SOCKET_ERROR
			|| setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout)) == SOCKET_ERROR)
		{
			throw std::runtime_error("Could not query the game server for its content manifest.");
		}

		page_header header{};
		if (!content::valid_hash(hash))
		{
			throw std::runtime_error("Invalid content manifest hash.");
		}

		std::ranges::copy(hash, header.hash.begin());
		std::random_device random;
		header.challenge = {random(), random()};
		std::string request{request_prefix};
		request.resize(request.size() + sizeof(header) + page_size);
		std::string data;
		for (std::size_t first = 0, pages = 1; first < pages;)
		{
			const auto count = std::min(batch_size, pages - first);
			std::array<bool, batch_size> received{};
			auto remaining = count;
			for (int attempt = 0; remaining && attempt < 3; ++attempt)
			{
				for (std::size_t i = 0; i < count; ++i)
				{
					if (cancelled)
					{
						throw std::runtime_error("Download cancelled.");
					}

					if (!received[i])
					{
						header.index = htonl(static_cast<std::uint32_t>(first + i));
						std::memcpy(request.data() + request_prefix.size(), &header, sizeof(header));
						if (send(sock, request.data(), static_cast<int>(request.size()), 0) == SOCKET_ERROR)
						{
							throw std::runtime_error("Could not send the content manifest query.");
						}
					}
				}

				const auto deadline = std::chrono::steady_clock::now() + 1s;
				while (remaining && std::chrono::steady_clock::now() < deadline)
				{
					if (cancelled)
					{
						throw std::runtime_error("Download cancelled.");
					}

					std::array<char, network::routing::max_payload_size> packet;
					const auto length = recv(sock, packet.data(), static_cast<int>(packet.size()), 0);
					if (length == SOCKET_ERROR)
					{
						const auto error = WSAGetLastError();
						if (error == WSAETIMEDOUT || error == WSAEWOULDBLOCK || error == WSAEMSGSIZE)
						{
							continue;
						}

						throw std::runtime_error("Could not reach the game server for its content manifest.");
					}

					if (accept_page({packet.data(), static_cast<std::size_t>(length)}, header, first,
						std::span{received}.first(count), data))
					{
						--remaining;
					}
				}
			}

			if (remaining)
			{
				throw std::runtime_error("The game server timed out while sending its content manifest.");
			}

			first += count;
			pages = (data.size() + page_size - 1) / page_size;
		}

		if (cancelled)
		{
			throw std::runtime_error("Download cancelled.");
		}

		if (utils::string::to_lower(utils::cryptography::sha256::compute(data, true)) != hash)
		{
			throw std::runtime_error("Could not verify the game server's content manifest.");
		}

		return data;
	}
}
