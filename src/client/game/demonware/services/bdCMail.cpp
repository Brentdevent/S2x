#include <std_include.hpp>
#include "../dw_include.hpp"

namespace demonware
{
	bdCMail::bdCMail() : service(29, "bdCMail") // bdMail
	{
		this->register_task(4, &bdCMail::getMail);
		this->register_task(5, &bdCMail::deleteMail);
		this->register_task(7, &bdCMail::sendMailWithDurationFromUser);
		this->register_task(9, &bdCMail::sendMailWithDuration);
		this->register_task(10, &bdCMail::getMailInfo);
	}

	void bdCMail::getMailInfo(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdCMail::getMail(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}

	void bdCMail::deleteMail(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}

	void bdCMail::sendMailWithDurationFromUser(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}

	void bdCMail::sendMailWithDuration(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}
}
