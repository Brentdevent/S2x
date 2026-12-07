#include <std_include.hpp>
#include "../dw_include.hpp"

namespace demonware
{
	bdMatchScheduler::bdMatchScheduler() : service(150, "bdMatchScheduler")
	{
		this->register_task(1, &bdMatchScheduler::listScheduledMatches);
		this->register_task(2, &bdMatchScheduler::getScheduledMatch);
		this->register_task(3, &bdMatchScheduler::recordScheduledMatchEvent);
		this->register_task(4, &bdMatchScheduler::listMatchEvents);
	}

	void bdMatchScheduler::listScheduledMatches(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}

	void bdMatchScheduler::getScheduledMatch(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}

	void bdMatchScheduler::recordScheduledMatchEvent(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}

	void bdMatchScheduler::listMatchEvents(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}
}
