#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "console/console.hpp"
#include "mode_switch.hpp"
#include "party.hpp"
#include "scheduler.hpp"
#include "upnp.hpp"

#include "game/content.hpp"
#include "game/content_manifest.hpp"
#include "game/mode_switch_arguments.hpp"
#include "game/party_invite.hpp"
#include "game/player_profile.hpp"
#include "game/types/discord.hpp"

#include <utils/finally.hpp>
#include <utils/flags.hpp>
#include <utils/hook.hpp>
#include <utils/nt.hpp>
#include <utils/string.hpp>

namespace discord
{
	namespace
	{
		using namespace game::native_discord;

		constexpr auto application_id = "1569752950874578984";

		utils::hook::detour initialize_hook;
		utils::hook::detour presence_hook;
		utils::hook::detour shutdown_hook;
		utils::hook::detour respond_hook;
		utils::hook::detour respond_to_request_hook;
		utils::hook::detour respond_to_all_requests_hook;
		utils::hook::detour serialize_reply_hook;

		const game::symbol<void(void*, char*, unsigned int, json_node*, unsigned int)> initialize_json{0x27F8D0, 0x125BB0};
		const game::symbol<int(void*, json_node**)> parse_json{0x27FF40, 0x126220};
		const game::symbol<bool(const json_node*)> is_json_object{0x27FCF0, 0x125FD0};
		const game::symbol<discord_presence> native_presence{0x6E8F470};
		const game::symbol<discord_presence> native_last_presence{0x6E8F4E0};
		const game::symbol<void()> clear_requests{0x1E1B80};
		const game::symbol<int(int)> profile_presence{0x46A5E0};
		const game::symbol<bool()> profile_allows_join{0x1E5980};
		const game::symbol<int(const game::SessionData*)> invites_blocked{0x827570};
		const game::symbol<std::uint32_t()> host_invite_token{0x1E4A10};
		const game::symbol<long(const wchar_t*, const wchar_t*)> register_launch{0x1997B0, 0x39050};

		const game::dvar_t* join_enabled{};
		bool initialized{};
		bool stopping{};
		discord_handlers stock_handlers{};

		std::string advertised_session;
		std::string advertised_endpoint;
		std::uint32_t advertised_token{};
		std::string join_secret;
		std::string last_signature;
		std::uint64_t refresh_at{};

		bool parse_rpc_json(json_document* document, const char* source)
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

		void register_settings()
		{
			if (join_enabled)
			{
				return;
			}

			join_enabled = game::Dvar_RegisterBool("discord_join", true, game::DVAR_FLAG_SAVED);
		}

		std::uint64_t unix_time()
		{
			return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::seconds>(
				std::chrono::system_clock::now().time_since_epoch()).count());
		}

		enum class presence_visibility
		{
			none,
			minimal,
			full,
		};

		presence_visibility get_presence_visibility()
		{
			if (game::environment::is_singleplayer())
			{
				return presence_visibility::full;
			}

			// MP's native builder (1E12F0) gates RPC on 5665 and activity details on 1940.
			const auto* enabled = game::Dvar_FindMalleableVar("5665");
			const auto profile = profile_presence(0);
			if (!enabled || !enabled->current.enabled || !profile)
			{
				return presence_visibility::none;
			}

			const auto* details = game::Dvar_FindMalleableVar("1940");
			return profile == 1 && details && details->current.enabled
				? presence_visibility::full : presence_visibility::minimal;
		}

		bool can_invite(party::session::connect_info& info, std::string& endpoint)
		{
			const auto* post_secret = game::Dvar_FindMalleableVar("744");

			if (stopping || !initialized || !join_enabled->current.enabled
				|| !post_secret || !post_secret->current.enabled || !profile_allows_join())
			{
				return false;
			}

			auto* party_data = party::get_invite_connect_info(info);
			if (!party_data || info.player_count >= info.max_players)
			{
				return false;
			}

			const auto* session = utils::hook::invoke<const game::SessionData*>(0x470F50_g, party_data);

			if (!session || invites_blocked(session) || !host_invite_token())
			{
				return false;
			}

			endpoint = upnp::get_endpoint(info.session.session_id);

			return !endpoint.empty();
		}

		bool can_join_advertised_session()
		{
			party::session::connect_info info{};
			std::string endpoint;

			return get_presence_visibility() == presence_visibility::full
				&& can_invite(info, endpoint) && info.session.session_id == advertised_session
				&& endpoint == advertised_endpoint && host_invite_token() == advertised_token;
		}

		std::string get_custom_map_title(const discord_presence& source)
		{
			if (stopping || !game::environment::uses_multiplayer_binary()
				|| game::virtual_lobby_loaded() || !game::CL_IsLocalClientInGame(game::LOCAL_CLIENT_0))
			{
				return {};
			}

			// MP marks its final activity with this secret before shutting down (1E15F0).
			if (source.match_secret && std::strcmp(source.match_secret, "signoff") == 0)
			{
				return {};
			}

			const auto& mode = game::environment::get_online_mode_info();
			const auto map = content::map_id_for_mode(party::loaded_map_name(), mode.token);
			if (map.empty() || content::is_stock_map_zone(map))
			{
				return {};
			}

			const auto* display_name = game::UI_GetMapDisplayName(map.c_str());
			const auto title = display_name ? content::display_title(display_name, map) : map;
			// Discord requires at least two characters. Count leading bytes in the validated UTF-8 title.
			const auto characters = std::ranges::count_if(title, [](const unsigned char byte)
			{
				return (byte & 0xC0) != 0x80;
			});

			return characters >= 2 ? title : map;
		}

		std::string get_custom_map_details(const std::string& title)
		{
			const auto gametype = party::loaded_gametype();
			const auto* display_name = game::environment::is_zombies()
				? game::UI_SafeTranslateString("PRESENCE_ZOMBIES")
				: game::UI_GetCustomizedGameTypeDefaultDisplayName(gametype.c_str());
			const auto mode = content::display_title(display_name ? display_name : "", gametype);
			const auto* format = game::UI_SafeTranslateString("PRESENCE_PLAYINGMP");
			if (mode.empty() || !format || !std::strstr(format, "&&1") || !std::strstr(format, "&&2"))
			{
				return title;
			}

			// Stock passes the gametype as &&1 and the map as &&2, in the player's language.
			game::ConversionArguments args{2, {mode.c_str(), title.c_str()}};
			char details[256]{};
			game::UI_ReplaceConversions(format, &args, details, sizeof(details));
			return content::display_title(details, title);
		}

		discord_presence adapt_presence(const discord_presence& source, const presence_visibility visibility)
		{
			auto value = source;
			// The refresh can see a cached full activity after privacy settings change.
			if (visibility != presence_visibility::full)
			{
				value = {};
				value.instance = 1;
				if (visibility == presence_visibility::minimal)
				{
					value.large_image = "s2_dil_app_logo";
				}
			}

			// Preserve native artwork, with a round S2x badge. The generic logo
			// already carries our branding, so it does not need a second badge.
			if (value.large_image && (std::strcmp(value.large_image, "s2_dil_app_logo") == 0
				|| std::strcmp(value.large_image, "s2_dil_default") == 0))
			{
				value.large_image = "s2x";
				value.large_text = "S2x";
				value.small_image = nullptr;
				value.small_text = nullptr;
			}
			else if (value.small_image && *value.small_image)
			{
				value.small_image = "s2x_round";
				value.small_text = "S2x";
			}

			// Retail Steam lobby secrets do not apply to S2x Custom Matches.
			value.party_id = nullptr;
			value.party_size = value.party_max = 0;
			value.match_secret = value.join_secret = value.spectate_secret = nullptr;

			if (game::environment::is_singleplayer())
			{
				return value;
			}

			party::session::connect_info info{};
			std::string endpoint;
			const auto joinable = visibility == presence_visibility::full && can_invite(info, endpoint);
			const auto session = joinable ? info.session.session_id : std::string{};
			const auto token = joinable ? host_invite_token() : 0;

			if (session != advertised_session || endpoint != advertised_endpoint || token != advertised_token)
			{
				// Requests belong to one advertised session; do not offer an old
				// request after leave, host migration, a port change or privacy change.
				clear_requests();
				advertised_session = session;
				advertised_endpoint = endpoint;
				advertised_token = token;
				refresh_at = 0;
				join_secret.clear();
			}

			if (!joinable)
			{
				return value;
			}

			const auto now = unix_time();

			if (now >= refresh_at)
			{
				join_secret = party::invite::encode({game::environment::is_zombies() ? "zm" : "mp",
					endpoint, session, now + party::invite::lifetime_seconds, token});
				refresh_at = now + 60;
			}

			value.party_id = advertised_session.c_str();
			value.party_size = info.player_count;
			value.party_max = info.max_players;
			value.join_secret = join_secret.c_str();

			return value;
		}

		int publish_presence(const discord_presence& source, const bool force)
		{
			const auto visibility = get_presence_visibility();
			auto value = adapt_presence(source, visibility);
			const auto title = visibility == presence_visibility::full ? get_custom_map_title(source) : std::string{};
			std::string details;
			if (!title.empty())
			{
				details = get_custom_map_details(title);
				value.details = details.c_str();
				value.large_image = "s2x";
				value.large_text = title.c_str();
				value.small_image = value.small_text = nullptr;
			}

			auto signature = join_secret + "|" + std::to_string(value.party_size)
				+ "|" + std::to_string(value.party_max) + "|" + std::to_string(static_cast<int>(visibility))
				+ "|" + title + "|" + details;
			if (!force && signature == last_signature)
			{
				return 0;
			}

			// Native UpdatePresence reads the borrowed strings during serialization (MP 19ABD0 / SP 3A3E0).
			const auto result = presence_hook.invoke<int>(&value);
			last_signature = std::move(signature);
			return result;
		}

		int presence_stub(const discord_presence* source)
		{
			if (!initialized || !source)
			{
				return 0;
			}

			return publish_presence(*source, true);
		}

		void accept_invite(const char* secret)
		{
			if (stopping || !secret || !join_enabled->current.enabled)
			{
				return;
			}

			const auto length = strnlen_s(secret, party::invite::max_secret_length + 1);
			const std::string_view secret_view{secret, length};
			const auto invite = party::invite::parse(secret_view, unix_time());

			if (!invite)
			{
				console::warn("[discord] Ignoring an invalid or expired S2x invite.\n");
				return;
			}

			const auto mode = invite->mode == "zm" ? game::environment::mode::zombies
				: game::environment::mode::multiplayer;

			if (mode != game::environment::get_mode())
			{
				mode_switch::join_invite(mode, secret_view, true);
				return;
			}

			if (game::is_local_play())
			{
				console::warn("[discord] Switch to online play before joining a Custom Match.\n");
				return;
			}

			// Native RunCallbacks is called from the game's frame (1E2180).
			// queue_session_join owns readiness, timeout and cancellation on main.
			party::queue_session_join(invite->endpoint, invite->session_id, invite->expires, false, invite->discord_token);
		}

		auto use_advertised_join_secret()
		{
			// The native notification and both UI response handlers check this
			// pointer. Scope the substitution so stock presence keeps its ownership.
			const auto previous = native_last_presence->join_secret;
			native_last_presence->join_secret = can_join_advertised_session() ? join_secret.c_str() : nullptr;

			return utils::finally([previous]
			{
				native_last_presence->join_secret = previous;
			});
		}

		void request_join(const void* request)
		{
			if (!request)
			{
				return;
			}

			const auto restore = use_advertised_join_secret();

			if (!native_last_presence->join_secret)
			{
				// The native inline user payload starts with its NUL-terminated ID.
				respond_hook.invoke<int>(request, 2);
				return;
			}

			if (stock_handlers.join_request)
			{
				stock_handlers.join_request(request);
			}
		}

		void respond_to_request_stub(const char* user_id, const int reply, const int slot)
		{
			const auto restore = use_advertised_join_secret();
			respond_to_request_hook.invoke<void>(user_id, reply, slot);
		}

		std::intptr_t respond_to_all_requests_stub(const int reply)
		{
			const auto restore = use_advertised_join_secret();
			return respond_to_all_requests_hook.invoke<std::intptr_t>(reply);
		}

		int respond_stub(const char* user_id, int reply)
		{
			if (reply == 1 && !can_join_advertised_session())
			{
				reply = 2;
			}

			return respond_hook.invoke<int>(user_id, reply);
		}

		std::size_t serialize_reply_stub(char* buffer, const std::size_t capacity,
			const char* user_id, const int reply, const int nonce)
		{
			const auto length = serialize_reply_hook.invoke<std::size_t>(buffer, capacity, user_id, reply, nonce);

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

		std::intptr_t initialize_stub(const char*, const discord_handlers* handlers, int, const char*)
		{
			register_settings();

			if (stopping)
			{
				return 0;
			}

			stock_handlers = handlers ? *handlers : discord_handlers{};
			auto adapted = stock_handlers;
			adapted.join_game = accept_invite;
			adapted.spectate_game = nullptr;
			adapted.join_request = game::environment::is_singleplayer() ? nullptr : request_join;

			const auto executable = utils::nt::library::get_by_address(initialize_stub).get_path().wstring();
			const auto command = mode_switch::arguments::quote(executable)
				+ L" -discord-launch -multiplayer -profile "
				+ mode_switch::arguments::quote(utils::string::convert(player_profile::name()));

			if (command.size() >= 1024)
			{
				console::error("[discord] Launch command exceeds the native registration limit.\n");
				return 0;
			}

			register_launch(utils::string::convert(application_id).c_str(), command.c_str());
			const auto result = initialize_hook.invoke<std::intptr_t>(application_id, &adapted, 0, nullptr);
			initialized = true;
			last_signature.clear();

			return result;
		}

		void shutdown_stub()
		{
			if (initialized)
			{
				shutdown_hook.invoke<void>();
			}

			initialized = false;
			join_secret.clear();
			advertised_session.clear();
			advertised_endpoint.clear();
			advertised_token = 0;
			last_signature.clear();
			refresh_at = 0;

			if (game::environment::uses_multiplayer_binary())
			{
				clear_requests();
			}
		}

		void tick()
		{
			if (stopping || !initialized)
			{
				return;
			}

			publish_presence(*native_presence.get(), false);
		}
	}

	class component final : public generic_component
	{
	public:
		void post_unpack() override
		{
			if (game::environment::is_dedicated())
			{
				return;
			}

			utils::hook::jump(game::select(0x1993F0, 0x38C90), parse_rpc_json);
			scheduler::once(register_settings, scheduler::main);
			initialize_hook.create(game::select(0x19A780, 0x3A030), initialize_stub);
			presence_hook.create(game::select(0x19ABD0, 0x3A3E0), presence_stub);
			shutdown_hook.create(game::select(0x19AB00, 0x3A310), shutdown_stub);

			if (game::environment::uses_multiplayer_binary())
			{
				// The native menu table uses the generic logo for MP (1E4A80).
				utils::hook::set<const char*>(0xE06070_g, "s2_dil_app_menu_mp");

				respond_hook.create(0x19A8D0_g, respond_stub);
				respond_to_request_hook.create(0x1E2050_g, respond_to_request_stub);
				respond_to_all_requests_hook.create(0x1E1EB0_g, respond_to_all_requests_stub);
				serialize_reply_hook.create(0x19B350_g, serialize_reply_stub);

				scheduler::loop(tick, scheduler::main, 250ms);
			}

			if (const auto invite = utils::flags::get_value("-discord-invite"))
			{
				scheduler::once([secret = *invite]
				{
					accept_invite(secret.c_str());
				}, scheduler::main);
			}
		}

		void pre_destroy() override
		{
			stopping = true;

			if (initialized)
			{
				shutdown_stub();
			}
		}
	};
}

REGISTER_COMPONENT(discord::component)
