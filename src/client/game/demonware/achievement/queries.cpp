#include <std_include.hpp>
#include "queries.hpp"
#include "orders.hpp"
#include "response.hpp"
#include "game/types/demonware.hpp"

namespace demonware::achievement_queries
{
	reward::action_result handle(const std::string_view action, const std::string_view json)
	{
		achievement_response::user_achievements_request request{};
		const auto scheduled = action == achievement_response::get_scheduled_user_achievements_action;
		const auto valid = scheduled
			? achievement_response::parse_get_scheduled_user_achievements_request(json, request.client_transaction)
			: action == achievement_response::get_user_achievements_action &&
				achievement_response::parse_get_user_achievements_request(json, request);
		if (!valid)
		{
			return {game::demonware::BD_REWARD_EVENTS_DATA_ERROR};
		}

		if (!achievement_store::is_available())
		{
			return {game::demonware::BD_SERVICE_NOT_AVAILABLE};
		}

		// Either fetch can arrive first at reset. A write failure must not block reads.
		const auto timestamp = static_cast<std::uint64_t>(time(nullptr));
		achievement_orders::persist_contract_resets(timestamp);

		auto response = scheduled
			? achievement_orders::scheduled_response(request.client_transaction, timestamp)
			: achievement_response::make_get_user_achievements_response(request, achievement_store::get_all());
		if (!response)
		{
			return {game::demonware::BD_REWARD_EVENTS_DATA_ERROR};
		}

		return {0, std::move(*response)};
	}
}
