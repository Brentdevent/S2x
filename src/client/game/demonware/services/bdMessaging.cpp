#include <std_include.hpp>
#include "../dw_include.hpp"

namespace demonware
{
	bdMessaging::bdMessaging() : service(6, "bdMessaging")
	{
		this->register_task(18, &bdMessaging::sendGlobalInstantMessages);
	}

	void bdMessaging::sendGlobalInstantMessages(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}
}
