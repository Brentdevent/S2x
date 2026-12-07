#include <std_include.hpp>
#include "../dw_include.hpp"

namespace demonware
{
	bdVoteRank::bdVoteRank() : service(55, "bdVoteRank")
	{
		this->register_task(3, &bdVoteRank::getVoteHistory);
	}

	void bdVoteRank::getVoteHistory(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}
}
