#include <std_include.hpp>
#include "../dw_include.hpp"

namespace demonware
{
	bdLinkedAccounts::bdLinkedAccounts() : service(86, "bdLinkedAccounts")
	{
		this->register_task(2, &bdLinkedAccounts::switchContextData);
		this->register_task(3, &bdLinkedAccounts::getLinkedAccounts);
	}

	void bdLinkedAccounts::switchContextData(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}

	void bdLinkedAccounts::getLinkedAccounts(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}
}
