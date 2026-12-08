#include <std_include.hpp>
#include "../dw_include.hpp"

namespace demonware
{
	bdRedeemableCodeService::bdRedeemableCodeService() : service(123, "bdRedeemableCodeService")
	{
		this->register_task(1, &bdRedeemableCodeService::redeemCode);
		this->register_task(2, &bdRedeemableCodeService::redeemPayload);
	}

	void bdRedeemableCodeService::redeemCode(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}

	void bdRedeemableCodeService::redeemPayload(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}
}
