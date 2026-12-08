#pragma once

namespace demonware
{
	class bdLinkedAccounts final : public service
	{
	public:
		bdLinkedAccounts();

	private:
		void switchContextData(service_server* server, byte_buffer* buffer) const;
		void getLinkedAccounts(service_server* server, byte_buffer* buffer) const;
	};
}
