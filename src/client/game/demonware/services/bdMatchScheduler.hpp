#pragma once

namespace demonware
{
	class bdMatchScheduler final : public service
	{
	public:
		bdMatchScheduler();

	private:
		void listScheduledMatches(service_server* server, byte_buffer* buffer) const;
		void getScheduledMatch(service_server* server, byte_buffer* buffer) const;
		void recordScheduledMatchEvent(service_server* server, byte_buffer* buffer) const;
		void listMatchEvents(service_server* server, byte_buffer* buffer) const;
	};
}
