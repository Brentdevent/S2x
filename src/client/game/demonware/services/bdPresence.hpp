#pragma once

namespace demonware
{
	class bdPresence final : public service
	{
	public:
		bdPresence();

	private:
		void setPresenceData(service_server* server, byte_buffer* buffer) const;
		void getPresenceData(service_server* server, byte_buffer* buffer) const;
	};
}
