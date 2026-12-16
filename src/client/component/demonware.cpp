#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include <tomcrypt.h>

#include <utils/concurrency.hpp>
#include <utils/hook.hpp>
#include <utils/memory.hpp>
#include <utils/nt.hpp>
#include <utils/thread.hpp>

#include "component/console/console.hpp"

#include "game/game.hpp"
#include "game/demonware/servers/lobby_server.hpp"
#include "game/demonware/servers/auth3_server.hpp"
#include "game/demonware/servers/stun_server.hpp"
#include "game/demonware/servers/umbrella_server.hpp"
#include "game/demonware/servers/uno_server.hpp"
#include "game/demonware/servers/glutton_server.hpp"
#include "game/demonware/servers/content_server.hpp"
#include "game/demonware/server_registry.hpp"
#include "game/demonware/marketplace/catalog.hpp"

#include "master_server.hpp"

#define TCP_BLOCKING true
#define UDP_BLOCKING false

namespace demonware
{
	namespace
	{
		std::atomic_bool exit_server{false};
		std::thread server_thread{};
		utils::concurrency::container<std::unordered_map<SOCKET, bool>> blocking_sockets{};
		utils::concurrency::container<std::unordered_map<SOCKET, tcp_server*>> socket_map{};
		server_registry<tcp_server> tcp_servers{};
		server_registry<udp_server> udp_servers{};
		std::unordered_map<void*, void*> original_imports{};
		tcp_server* find_server(const SOCKET socket)
		{
			return socket_map.access<tcp_server*>([&](const std::unordered_map<SOCKET, tcp_server*>& map) -> tcp_server*
			{
				const auto entry = map.find(socket);
				if (entry == map.end())
				{
					return nullptr;
				}

				return entry->second;
			});
		}

		bool socket_link(const SOCKET socket, const uint32_t address)
		{
			auto* server = tcp_servers.find(address);
			if (!server)
			{
				return false;
			}

			socket_map.access([&](std::unordered_map<SOCKET, tcp_server*>& map)
			{
				map[socket] = server;
			});

			return true;
		}

		void socket_unlink(const SOCKET socket)
		{
			socket_map.access([&](std::unordered_map<SOCKET, tcp_server*>& map)
			{
				const auto entry = map.find(socket);
				if (entry != map.end())
				{
					map.erase(entry);
				}
			});
		}

		bool is_socket_blocking(const SOCKET socket, const bool def)
		{
			return blocking_sockets.access<bool>([&](std::unordered_map<SOCKET, bool>& map)
			{
				const auto entry = map.find(socket);
				if (entry == map.end())
				{
					return def;
				}

				return entry->second;
			});
		}

		void remove_blocking_socket(const SOCKET socket)
		{
			blocking_sockets.access([&](std::unordered_map<SOCKET, bool>& map)
			{
				const auto entry = map.find(socket);
				if (entry != map.end())
				{
					map.erase(entry);
				}
			});
		}

		void add_blocking_socket(const SOCKET socket, const bool block)
		{
			blocking_sockets.access([&](std::unordered_map<SOCKET, bool>& map)
			{
				map[socket] = block;
			});
		}

		void server_main()
		{
			exit_server = false;

			while (!exit_server)
			{
				tcp_servers.frame();
				udp_servers.frame();
				std::this_thread::sleep_for(50ms);
			}
		}

		namespace io
		{
			int getaddrinfo_stub(const char* name, const char* service,
			                     const addrinfo* hints, addrinfo** res)
			{
#ifndef NDEBUG
				printf("[ network ]: [getaddrinfo]: \"%s\" \"%s\"\n", name, service);
#endif

				base_server* server = tcp_servers.find(name);
				if (!server)
				{
					server = udp_servers.find(name);
				}

				if (!server)
				{
					return getaddrinfo(name, service, hints, res);
				}

				const auto address = utils::memory::get_allocator()->allocate<sockaddr>();
				const auto ai = utils::memory::get_allocator()->allocate<addrinfo>();

				auto in_addr = reinterpret_cast<sockaddr_in*>(address);
				in_addr->sin_addr.s_addr = server->get_address();
				in_addr->sin_family = AF_INET;

				ai->ai_family = AF_INET;
				ai->ai_socktype = SOCK_STREAM;
				ai->ai_addr = address;
				ai->ai_addrlen = sizeof(sockaddr);
				ai->ai_next = nullptr;
				ai->ai_flags = 0;
				ai->ai_protocol = 0;
				ai->ai_canonname = const_cast<char*>(name);

				*res = ai;

				return 0;
			}

			void freeaddrinfo_stub(addrinfo* ai)
			{
				if (!utils::memory::get_allocator()->find(ai))
				{
					return freeaddrinfo(ai);
				}

				utils::memory::get_allocator()->free(ai->ai_addr);
				utils::memory::get_allocator()->free(ai);
			}

			int getpeername_stub(const SOCKET s, sockaddr* addr, socklen_t* addrlen)
			{
				auto* server = find_server(s);

				if (server)
				{
					auto in_addr = reinterpret_cast<sockaddr_in*>(addr);
					in_addr->sin_addr.s_addr = server->get_address();
					in_addr->sin_family = AF_INET;
					*addrlen = sizeof(sockaddr);

					return 0;
				}

				return getpeername(s, addr, addrlen);
			}

			int getsockname_stub(const SOCKET s, sockaddr* addr, socklen_t* addrlen)
			{
				auto* server = find_server(s);

				if (server)
				{
					auto in_addr = reinterpret_cast<sockaddr_in*>(addr);
					in_addr->sin_addr.s_addr = server->get_address();
					in_addr->sin_family = AF_INET;
					*addrlen = sizeof(sockaddr);

					return 0;
				}

				return getsockname(s, addr, addrlen);
			}

			hostent* gethostbyname_stub(const char* name)
			{
#ifndef NDEBUG
				printf("[ network ]: [gethostbyname]: \"%s\"\n", name);
#endif

				base_server* server = tcp_servers.find(name);
				if (!server)
				{
					server = udp_servers.find(name);
				}

				uint32_t resolved_address{};
				if (!server)
				{
#pragma warning(push)
#pragma warning(disable: 4996)
					auto* result = gethostbyname(name);
#pragma warning(pop)
					if (result)
					{
						return result;
					}

					// Windows may not resolve the local hostname without an active network adapter.
					// bdNet requires at least one local address, so use loopback only for that lookup.
					char hostname[256]{};
					if (gethostname(hostname, static_cast<int>(sizeof(hostname))) == SOCKET_ERROR ||
						_stricmp(name, hostname) != 0)
					{
						return nullptr;
					}

					resolved_address = htonl(INADDR_LOOPBACK);
				}
				else
				{
					resolved_address = server->get_address();
				}

				static thread_local in_addr address{};
				address.s_addr = resolved_address;

				static thread_local in_addr* addr_list[2]{};
				addr_list[0] = &address;
				addr_list[1] = nullptr;

				static thread_local hostent host{};
				host.h_name = const_cast<char*>(name);
				host.h_aliases = nullptr;
				host.h_addrtype = AF_INET;
				host.h_length = sizeof(in_addr);
				host.h_addr_list = reinterpret_cast<char**>(addr_list);

				return &host;
			}

			int connect_stub(const SOCKET s, const struct sockaddr* addr, const int len)
			{
				if (len == sizeof(sockaddr_in))
				{
					const auto* in_addr = reinterpret_cast<const sockaddr_in*>(addr);
					if (socket_link(s, in_addr->sin_addr.s_addr)) return 0;
				}

				return connect(s, addr, len);
			}

			int closesocket_stub(const SOCKET s)
			{
				if (auto* server = find_server(s))
				{
					server->disconnect(s);
				}

				remove_blocking_socket(s);
				socket_unlink(s);

				return closesocket(s);
			}

			int send_stub(const SOCKET s, const char* buf, const int len, const int flags)
			{
				auto* server = find_server(s);

				if (server)
				{
					server->handle_input(s, buf, len);
					return len;
				}

				return send(s, buf, len, flags);
			}

			int recv_stub(const SOCKET s, char* buf, const int len, const int flags)
			{
				auto* server = find_server(s);

				if (server)
				{
					if (server->pending_data(s))
					{
						return static_cast<int>(server->handle_output(s, buf, len));
					}
					else
					{
						WSASetLastError(WSAEWOULDBLOCK);
						return -1;
					}
				}

				return recv(s, buf, len, flags);
			}

			int sendto_stub(const SOCKET s, const char* buf, const int len, const int flags, const sockaddr* to,
			                const int tolen)
			{
				const auto* in_addr = reinterpret_cast<const sockaddr_in*>(to);
				auto* server = udp_servers.find(in_addr->sin_addr.s_addr);

				if (server)
				{
					server->handle_input(buf, len, {s, to, tolen});
					return len;
				}

				return sendto(s, buf, len, flags, to, tolen);
			}

			int recvfrom_stub(const SOCKET s, char* buf, const int len, const int flags, struct sockaddr* from,
			                  int* fromlen)
			{
				const auto receive_packet = [&]()
				{
					const auto result = recvfrom(s, buf, len, flags, from, fromlen);
					if (result <= 0 || !from || !fromlen || *fromlen < sizeof(sockaddr_in)
						|| from->sa_family != AF_INET)
					{
						return result;
					}

					const auto* address = reinterpret_cast<const sockaddr_in*>(from);
					if (s == *game::ip_socket && master_server::handle_incoming_packet(
						buf, result, address->sin_addr.s_addr, address->sin_port))
					{
						WSASetLastError(WSAEWOULDBLOCK);
						return SOCKET_ERROR;
					}

					return result;
				};

				// Not supported yet
				if (is_socket_blocking(s, UDP_BLOCKING))
				{
					return receive_packet();
				}

				size_t result = 0;
				udp_servers.for_each([&](udp_server& server)
				{
					if (server.pending_data(s))
					{
						result = server.handle_output(
							s, buf, static_cast<size_t>(len), from, fromlen);
					}
				});

				if (result)
				{
					return static_cast<int>(result);
				}

				return receive_packet();
			}

			int select_stub(const int nfds, fd_set* readfds, fd_set* writefds, fd_set* exceptfds,
			                struct timeval* timeout)
			{
				if (exit_server)
				{
					return select(nfds, readfds, writefds, exceptfds, timeout);
				}

				auto result = 0;
				std::vector<SOCKET> read_sockets;
				std::vector<SOCKET> write_sockets;

				socket_map.access([&](std::unordered_map<SOCKET, tcp_server*>& sockets)
				{
					for (auto& s : sockets)
					{
						if (readfds)
						{
							if (FD_ISSET(s.first, readfds))
							{
								if (s.second->pending_data(s.first))
								{
									read_sockets.push_back(s.first);
									FD_CLR(s.first, readfds);
								}
							}
						}

						if (writefds)
						{
							if (FD_ISSET(s.first, writefds))
							{
								write_sockets.push_back(s.first);
								FD_CLR(s.first, writefds);
							}
						}

						if (exceptfds)
						{
							if (FD_ISSET(s.first, exceptfds))
							{
								FD_CLR(s.first, exceptfds);
							}
						}
					}
				});

				if ((!readfds || readfds->fd_count == 0) && (!writefds || writefds->fd_count == 0))
				{
					timeout->tv_sec = 0;
					timeout->tv_usec = 0;
				}

				result = select(nfds, readfds, writefds, exceptfds, timeout);
				if (result < 0) result = 0;

				for (const auto& socket : read_sockets)
				{
					if (readfds)
					{
						FD_SET(socket, readfds);
						result++;
					}
				}

				for (const auto& socket : write_sockets)
				{
					if (writefds)
					{
						FD_SET(socket, writefds);
						result++;
					}
				}

				return result;
			}

			int ioctlsocket_stub(const SOCKET s, const long cmd, u_long* argp)
			{
				if (static_cast<unsigned long>(cmd) == (FIONBIO))
				{
					add_blocking_socket(s, *argp == 0);
				}

				return ioctlsocket(s, cmd, argp);
			}
		}

		void register_hook(const std::string& process, void* stub)
		{
			const utils::nt::library game_module{};

			std::optional<std::pair<void*, void*>> result{};
			if (!result) result = utils::hook::iat(game_module, "wsock32.dll", process, stub);
			if (!result) result = utils::hook::iat(game_module, "WS2_32.dll", process, stub);

			if (!result)
			{
				throw std::runtime_error("Failed to hook: " + process);
			}

			original_imports[result->first] = result->second;
		}

		BOOL WINAPI internet_get_connected_state_stub(LPDWORD flags, DWORD reserved)
		{
			return TRUE;
		}

		bool decrypt_auth_ticket(const unsigned char* key, const unsigned char* iv, const unsigned char* input,
			unsigned char* output, const unsigned int size)
		{
			symmetric_CBC cbc{};
			if (cbc_start(find_cipher("3des"), iv, key, 24, 0, &cbc) != CRYPT_OK)
			{
				return false;
			}

			const auto result = cbc_decrypt(input, output, size, &cbc);
			cbc_done(&cbc);
			return result == CRYPT_OK;
		}

		bool online_data_qos_ready_stub()
		{
			return true;
		}

		void return_true(const size_t address)
		{
			static constexpr std::uint8_t code[] = {0x33, 0xC0, 0xFF, 0xC0, 0xC3};
			utils::hook::copy(address, code, sizeof(code));
		}
	}

	class component final : public generic_component
	{
	public:
		component()
		{
			udp_servers.create<stun_server>("ww2-stun.us.demonware.net");
			udp_servers.create<stun_server>("ww2-stun.eu.demonware.net");
			udp_servers.create<stun_server>("ww2-stun.jp.demonware.net");
			udp_servers.create<stun_server>("ww2-stun.au.demonware.net");

			udp_servers.create<stun_server>("stun.us.demonware.net");
			udp_servers.create<stun_server>("stun.eu.demonware.net");
			udp_servers.create<stun_server>("stun.jp.demonware.net");
			udp_servers.create<stun_server>("stun.au.demonware.net");

			tcp_servers.create<auth3_server>("ww2-pc-auth3.prod.demonware.net");
			tcp_servers.create<lobby_server>("ww2-pc-lobby.prod.demonware.net");
			tcp_servers.create<umbrella_server>("prod.umbrella.demonware.net");
			tcp_servers.create<uno_server>("prod.uno.demonware.net");
			tcp_servers.create<glutton_server>("pipes-prod-glutton.public.aws.demonware.net");
			tcp_servers.create<content_server>("s2x-content.demonware.net");
		}

		void post_load() override
		{
			register_hook("send", io::send_stub);
			register_hook("recv", io::recv_stub);
			register_hook("sendto", io::sendto_stub);
			register_hook("recvfrom", io::recvfrom_stub);
			register_hook("connect", io::connect_stub);
			register_hook("select", io::select_stub);
			register_hook("closesocket", io::closesocket_stub);
			register_hook("ioctlsocket", io::ioctlsocket_stub);
			register_hook("getaddrinfo", io::getaddrinfo_stub);
			register_hook("freeaddrinfo", io::freeaddrinfo_stub);
			register_hook("getpeername", io::getpeername_stub);
			register_hook("getsockname", io::getsockname_stub);

			if (game::environment::uses_multiplayer_binary())
			{
				register_hook("gethostbyname", io::gethostbyname_stub);

				// Allow offline play
				auto* internet_state_import = utils::nt::library{}.get_iat_entry("wininet.dll", "InternetGetConnectedState");
				if (internet_state_import) utils::hook::set(internet_state_import, internet_get_connected_state_stub);
			}
		}

		void post_unpack() override
		{
			// Validate and publish the immutable captured Marketplace catalog before
			// the Demonware worker can service task 99 or 111. Resource parsing never
			// runs concurrently with a request and no engine/TLS function is involved.
			marketplace_catalog::initialize_embedded();
			const auto& catalog = marketplace_catalog::get_embedded();
			if (catalog.status == marketplace_catalog::load_status::ready && catalog.value)
			{
				console::demonware(
					"[DW] captured Marketplace catalog ready (SKUs=%zu, products=%zu)\n",
					catalog.value->skus().size(), catalog.value->products().size());
			}
			else if (catalog.status == marketplace_catalog::load_status::missing)
			{
				console::error(
					"[DW] captured Marketplace catalog missing; tasks 99/111 will fail closed (%s)\n",
					catalog.error.c_str());
			}
			else
			{
				console::error(
					"[DW] captured Marketplace catalog invalid; tasks 99/111 will fail closed (%s)\n",
					catalog.error.c_str());
			}
			server_thread = utils::thread::create_named_thread("Demonware", server_main);

			// Skip bdAuth::validateResponseSignature
			utils::hook::set(game::select(0xA7ABA0, 0x7B3FF0), 0xC301B0); // bdRSAKey::importKey
			return_true(game::select(0xA7ACC0, 0x7B4110)); // bdRSAKey::verifySignatureSHA256

			utils::hook::set<uint8_t>(game::select(0xA249F7, 0x77FC87) + 3, 0x0); // CURLOPT_SSL_VERIFYPEER
			utils::hook::set<uint8_t>(game::select(0xA249E0, 0x77FC70) + 3, 0xAF); // CURLOPT_SSL_VERIFYHOST

			utils::hook::set<uint8_t>(game::select(0xC62D0C, 0x96FD8C) + 4, 0x0); // HTTPS -> HTTP

			utils::hook::copy_string(game::select(0xC62F50, 0x96FA30), "http://prod.umbrella.demonware.net");
			utils::hook::copy_string(game::select(0xC62F28, 0x96FA08), "http://cert.umbrella.demonware.net");
			utils::hook::copy_string(game::select(0xC62F00, 0x96F9E0), "http://dev.umbrella.demonware.net");
			utils::hook::copy_string(game::select(0xB4A998, 0x861958),
				"http://prod.umbrella.demonware.net/v1.0/");

			utils::hook::copy_string(game::select(0xB4AA88, 0x861A48), "http://prod.uno.demonware.net/v1.0/");

			if (utils::nt::is_wine())
			{
				// Wine 11.18 cannot create a BCrypt 3DES key. Use the same CBC cipher as the
				// local auth server at the game's ticket decrypt call, before ticket validation.
				utils::hook::call(game::select(0xA5A9B4, 0x79EE94), decrypt_auth_ticket);
			}

			if (game::environment::uses_multiplayer_binary())
			{
				utils::hook::jump(0x200C90_g, online_data_qos_ready_stub);

				utils::hook::copy_string(0xB4AB98_g,
					"http://pipes-prod-glutton.public.aws.demonware.net/v1.0");
			}

			utils::hook::copy_string(game::select(0xC63F90, 0x9705D0), "http://%s:%d/auth/");
		}

		void pre_destroy() override
		{
			exit_server = true;
			if (server_thread.joinable())
			{
				server_thread.join();
			}

			for (const auto& import : original_imports)
			{
				utils::hook::set(import.first, import.second);
			}
		}
	};
}

REGISTER_COMPONENT(demonware::component)
