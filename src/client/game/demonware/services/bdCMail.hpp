#pragma once

namespace demonware
{
	class bdCMail final : public service
	{
	public:
		bdCMail();

	private:
		void getMailInfo(service_server* server, byte_buffer* buffer) const;
		void getMail(service_server* server, byte_buffer* buffer) const;
		void deleteMail(service_server* server, byte_buffer* buffer) const;
		void sendMailWithDurationFromUser(service_server* server, byte_buffer* buffer) const;
		void sendMailWithDuration(service_server* server, byte_buffer* buffer) const;
	};
}
