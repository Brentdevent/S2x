#include <std_include.hpp>
#include "rpc.hpp"

#include "component/console/console.hpp"
#include "game/game.hpp"

namespace discord::rpc
{
	namespace
	{
		using game::native_discord::json_document;
		using game::native_discord::json_node;

		const game::symbol<void(void*, char*, unsigned int, json_node*, unsigned int)> initialize_json{0x27F8D0, 0x125BB0};
		const game::symbol<int(void*, json_node**)> parse_json{0x27FF40, 0x126220};
		const game::symbol<bool(const json_node*)> is_json_object{0x27FCF0, 0x125FD0};
	}

	bool parse_message(json_document* document, const char* source)
	{
		// The reader ignores parse failures and still calls the native getters.
		// An empty object (27F430 / 125770) keeps those lookups safe.
		static json_node empty_object{0x1FFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF};
		*document = {};
		document->root = &empty_object;

		if (!source)
		{
			return false;
		}

		const auto length = strnlen_s(source, sizeof(document->buffer));

		if (length >= sizeof(document->buffer))
		{
			console::warn("[discord] Ignoring an oversized RPC message.\n");
			return false;
		}

		// Modern join requests exceed the native 32-node pool. RPC documents
		// are consumed on the IO thread before the next read (19A060 / 39910);
		// callbacks receive copies, so this storage need not cross threads.
		thread_local json_node nodes[sizeof(document->buffer) / 2];
		std::memcpy(document->buffer, source, length);
		initialize_json(document->parser, document->buffer, static_cast<unsigned int>(length),
			nodes, static_cast<unsigned int>(std::size(nodes)));
		json_node* root{};
		const auto count = parse_json(document->parser, &root);

		// Native errors are negative; treating them as true caused the crash.
		if (count <= 0 || !root || !is_json_object(root))
		{
			console::warn("[discord] Ignoring an invalid RPC message.\n");
			return false;
		}

		document->length = length;
		document->root = root;
		return true;
	}

	std::size_t adapt_reply(char* buffer, const std::size_t capacity, const std::size_t length, const int reply)
	{
		// This embedded RPC predates the current CLOSE_ACTIVITY_REQUEST name.
		// Preserve native JSON escaping, nonce generation and queue ownership.
		if (reply == 1 || !length || length >= capacity)
		{
			return length;
		}

		std::string payload{buffer, length};
		constexpr std::string_view old_name = "CLOSE_ACTIVITY_JOIN_REQUEST";

		if (const auto offset = payload.find(old_name); offset != std::string::npos)
		{
			payload.replace(offset, old_name.size(), "CLOSE_ACTIVITY_REQUEST");
			std::memcpy(buffer, payload.c_str(), payload.size() + 1);
			return payload.size();
		}

		return length;
	}
}
