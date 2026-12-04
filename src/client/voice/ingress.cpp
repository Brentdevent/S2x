#include <std_include.hpp>

#include "ingress.hpp"
#include "packets.hpp"
#include "peers.hpp"
#include "roster.hpp"

#include "component/network.hpp"
#include "component/scheduler.hpp"
#include "game/packet_routing.hpp"

#include <utils/hook.hpp>

#include <atomic>
#include <mutex>

namespace voice::ingress
{
	namespace
	{
		using clock = std::chrono::steady_clock;

		struct endpoint
		{
			std::uint32_t ip{};
			std::uint16_t port{};

			bool operator==(const endpoint&) const = default;
		};

		struct speaker
		{
			std::uint64_t xuid{};
			endpoint address{};

			bool operator==(const speaker&) const = default;
		};

		struct party_members
		{
			const game::SessionData* session{};
			std::uint64_t session_id{};
			bool hosting{};
			std::array<speaker, 48> speakers{};
		};

		struct party_limit
		{
			party_members members{};
			std::array<clock::time_point, 48> next_frame{};
		};

		std::mutex members_mutex;
		std::array<party_limit, 3> parties{};

		party_members read_members(const int index)
		{
			auto* party = game::Lobby_GetPartyData(index);
			if (!roster::allows_voice(party))
			{
				return {};
			}

			const auto* session = party->session;
			party_members result{session, session->sessionId, game::Party_AreWeHost(party) != 0};
			if (!result.hosting && (!network::is_raw_address(&party->hostAddress)
				|| !peers::matches_member(session, party->hostIndex, party->hostAddress)))
			{
				return {};
			}

			for (auto i = 0u; i < result.speakers.size(); ++i)
			{
				const auto& member = session->members[i];
				const auto& source = result.hosting ? member.address : party->hostAddress;
				if (member.active && (!result.hosting || network::is_raw_address(&source)))
				{
					result.speakers[i] = {member.xuid, {source.addr, source.port}};
				}
			}

			return result;
		}

		void refresh_members()
		{
			// Only the main thread reads party membership. The server queue uses this copy.
			for (auto i = 0u; i < parties.size(); ++i)
			{
				const auto current = read_members(i);
				std::lock_guard lock(members_mutex);
				auto& party = parties[i];
				const bool new_session = current.session != party.members.session
					|| current.session_id != party.members.session_id || current.hosting != party.members.hosting;
				for (auto slot = 0u; slot < current.speakers.size(); ++slot)
				{
					if (new_session || current.speakers[slot] != party.members.speakers[slot])
					{
						party.next_frame[slot] = {};
					}
				}

				party.members = current;
			}
		}

		// NET_QueueClientPacket has one producer. NET_GetDeferredClientPacket drains
		// the same 16 slots on the main thread. The two counters are native atomics.
		struct deferred_queue
		{
			std::array<std::uint64_t, 16> speakers{};

			bool has_room(const std::uint64_t speaker, const std::uint32_t read, const std::uint32_t write) const
			{
				const auto pending = write - read;
				constexpr auto reserved_slots = 4;
				if (pending >= speakers.size() - reserved_slots)
				{
					return false;
				}

				// Leave room for control traffic and prevent one speaker occupying the queue.
				constexpr auto max_pending_per_speaker = 4;
				auto count = 0;
				for (auto i = 0u; i < pending; ++i)
				{
					if (speakers[(read + i) % speakers.size()] == speaker && ++count >= max_pending_per_speaker)
					{
						return false;
					}
				}

				return true;
			}
		};

		deferred_queue queue;

		std::uint32_t queue_index(const std::size_t address)
		{
			return std::atomic_ref(*reinterpret_cast<std::uint32_t*>(address)).load(std::memory_order_relaxed);
		}

		bool admit(const endpoint from, const packets::header& header, const clock::time_point now,
			std::uint64_t* queued_speaker)
		{
			std::lock_guard lock(members_mutex);
			auto& party = parties[header.party];
			const auto& member = party.members.speakers[header.talker];
			if (!member.xuid || member.address != from || (party.members.hosting && !header.recipients))
			{
				return false;
			}

			constexpr auto frame_time = std::chrono::microseconds{1'000'000 / 64};
			auto& next = party.next_frame[header.talker];
			const auto finish = std::max(now, next) + frame_time * header.frames;
			if (finish > now + frame_time * packets::max_frames)
			{
				return false;
			}

			if (queued_speaker)
			{
				*queued_speaker = member.xuid;
			}

			next = finish;
			return true;
		}

		// Whitespace skipped by the native command tokenizer (0x64BA70). A newline
		// terminates the OOB command before tokenization.
		constexpr std::string_view command_space = " \a\b\t\v\f\r\x18\x19\x1A\x1B";

		bool can_start_voice_command(const char c)
		{
			return c == 'v' || c == 'V' || c == '"' || c == '/' || command_space.find(c) != std::string_view::npos;
		}

		bool is_voice_command(std::string_view line)
		{
			// The native reader stores at most 1023 characters of the command line.
			line = line.substr(0, 1023);
			line = line.substr(0, line.find_first_of("\0\n", 0, 2));
			while (!line.empty())
			{
				const auto first = line.find_first_not_of(command_space);
				if (first == std::string_view::npos)
				{
					return false;
				}

				line.remove_prefix(first);
				if (!line.starts_with("/*"))
				{
					break;
				}

				const auto end = line.find("*/", 2);
				if (end == std::string_view::npos)
				{
					return false;
				}

				line.remove_prefix(end + 2);
			}

			const bool quoted = line.starts_with('"');
			if (quoted)
			{
				line.remove_prefix(1);
			}

			if (line.empty() || (line.front() != 'v' && line.front() != 'V'))
			{
				return false;
			}

			line.remove_prefix(1);
			if (quoted)
			{
				return line.empty() || line.front() == '"';
			}

			return line.empty() || command_space.find(line.front()) != std::string_view::npos
				|| line.starts_with("//") || line.starts_with("/*");
		}

		bool allow_packet(const game::netadr_s& from, const game::msg_t& message, std::uint64_t* queued_speaker)
		{
			if (!message.data || message.cursize < 0 || message.cursize > message.maxsize)
			{
				return false;
			}

			if (message.cursize < 5)
			{
				return true;
			}

			const std::string_view wire{message.data, static_cast<std::size_t>(message.cursize)};
			if (!wire.starts_with("\xFF\xFF\xFF\xFF"))
			{
				return true;
			}

			const auto command = wire.substr(4);
			if (!can_start_voice_command(command.front()) || !network::is_raw_address(&from))
			{
				return true;
			}

			// Native speech has a one-letter command and a NUL terminator. Keep other
			// commands on their original path, including the stock connectivity probe.
			if (command.size() < 2 || (command[0] != 'v' && command[0] != 'V') || command[1] != '\0')
			{
				return !is_voice_command(command);
			}

			packets::header header{};
			return packets::read_header(command.substr(2), header)
				&& admit({from.addr, from.port}, header, clock::now(), queued_speaker);
		}

		void queue_packet(const game::netadr_s* from, const game::msg_t* message)
		{
			if (message->cursize < 0 || static_cast<std::size_t>(message->cursize) > network::routing::max_payload_size)
			{
				return;
			}

			std::uint64_t speaker{};
			if (!allow_packet(*from, *message, &speaker))
			{
				return;
			}

			const auto write = queue_index(0xAC92204_g);
			if (speaker && !queue.has_room(speaker, queue_index(0xAC92200_g), write))
			{
				return;
			}

			queue.speakers[write % queue.speakers.size()] = speaker;
			game::NET_QueueClientPacket(from, message);
		}

		void dispatch_socket_packet(game::netadr_s* from, game::msg_t* message)
		{
			if (allow_packet(*from, *message, nullptr))
			{
				utils::hook::invoke<void>(0x90200_g, from, message);
			}
		}
	}

	void reset()
	{
		std::lock_guard lock(members_mutex);
		parties = {};
	}

	void initialize()
	{
		scheduler::loop(refresh_members, scheduler::main);
		utils::hook::call(0x6DF2DD_g, queue_packet);
		utils::hook::call(0x6E08E7_g, queue_packet);

		// 0x916F6 dispatches a fresh socket read. The adjacent 0x916A6
		// dispatches a packet already admitted to the queue.
		utils::hook::call(0x916F6_g, dispatch_socket_packet);
	}
}
