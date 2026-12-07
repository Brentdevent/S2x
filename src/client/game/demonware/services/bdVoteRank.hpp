#pragma once

namespace demonware
{
	class bdVoteRank final : public service
	{
	public:
		bdVoteRank();

	private:
		void getVoteHistory(service_server* server, byte_buffer* buffer) const;
	};
}
