#include <std_include.hpp>
#include "../dw_include.hpp"

namespace demonware
{
	bdPresence::bdPresence() : service(103, "bdPresence")
	{
		this->register_task(1, &bdPresence::setPresenceData);
		this->register_task(3, &bdPresence::getPresenceData);
	}

	void bdPresence::setPresenceData(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdPresence::getPresenceData(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}
}
