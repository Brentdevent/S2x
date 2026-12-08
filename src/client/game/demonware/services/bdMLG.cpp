#include <std_include.hpp>
#include "../dw_include.hpp"

namespace demonware
{
	bdMLG::bdMLG() : service(151, "bdMLG")
	{
		this->register_task(1, &bdMLG::isUserRegistered);
	}

	void bdMLG::isUserRegistered(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}
}
