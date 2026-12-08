#pragma once

namespace demonware
{
	class bdMessaging final : public service
	{
	public:
		bdMessaging();

	private:
		void sendGlobalInstantMessages(service_server* server, byte_buffer* buffer) const;
	};
}
