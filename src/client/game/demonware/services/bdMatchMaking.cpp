#include <std_include.hpp>
#include "../dw_include.hpp"

#include "game/demonware/runtime_context.hpp"

#include <utils/cryptography.hpp>

namespace demonware
{
	bdMatchMaking::bdMatchMaking() : service(138, "bdMatchMaking")
	{
		this->register_task(1, &bdMatchMaking::createSession);
		this->register_task(2, &bdMatchMaking::updateSession);
		this->register_task(3, &bdMatchMaking::deleteSession);
		this->register_task(4, &bdMatchMaking::findSessionFromID);
		this->register_task(5, &bdMatchMaking::findSessions);
		this->register_task(6, &bdMatchMaking::notifyJoin);
		this->register_task(8, &bdMatchMaking::inviteToSession);
		this->register_task(9, &bdMatchMaking::submitPerformance);
		this->register_task(10, &bdMatchMaking::getPerformanceValues);
		this->register_task(11, &bdMatchMaking::getSessionInvites);
		this->register_task(12, &bdMatchMaking::updateSessionPlayers);
		this->register_task(13, &bdMatchMaking::findSessionsPaged);
		this->register_task(14, &bdMatchMaking::findSessionsByEntityIDs);
		this->register_task(15, &bdMatchMaking::findSessionsFromIDs);
		this->register_task(16, &bdMatchMaking::findSessionsTwoPass);
		this->register_task(18, &bdMatchMaking::submitAndGetPerformance);
		this->register_task(19, &bdMatchMaking::requestSessionID);
		this->register_task(20, &bdMatchMaking::initializeSession);

		// These Ranked Play names come from the WWII call sites.
		this->register_task(21, &bdMatchMaking::commitToRankedMatch);
		this->register_task(23, &bdMatchMaking::clearRankedMatchCommitment);
		this->register_task(25, &bdMatchMaking::getRankedPlaySeasonStartMMR);
		this->register_task(26, &bdMatchMaking::submitRankedPlaySeasonStartMMR);
	}

	void bdMatchMaking::createSession(service_server* server, byte_buffer* /*buffer*/) const
	{
		const auto identity = runtime_context::get_snapshot();
		if (!identity)
		{
			server->create_reply(this->task_id(), BD_SERVICE_NOT_AVAILABLE).send();
			return;
		}
		auto id = std::make_unique<bdSessionID>();
		id->session_id = identity->user_id;

		auto reply = server->create_reply(this->task_id());
		reply.add(id);
		reply.send();
	}

	void bdMatchMaking::updateSession(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdMatchMaking::deleteSession(service_server* server, byte_buffer* buffer) const
	{
		bdSessionID id;
		id.deserialize(buffer);

		byte_buffer out_data;
		id.serialize(&out_data);

		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdMatchMaking::findSessionFromID(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdMatchMaking::findSessions(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdMatchMaking::getPerformanceValues(service_server* server, byte_buffer* /*buffer*/) const
	{
		const auto identity = runtime_context::get_snapshot();
		if (!identity)
		{
			server->create_reply(this->task_id(), BD_SERVICE_NOT_AVAILABLE).send();
			return;
		}
		auto result = std::make_unique<bdPerformanceValue>();
		result->user_id = identity->user_id;
		result->performance = 10.0f;

		auto reply = server->create_reply(this->task_id());
		reply.add(result);
		reply.send();
	}

	void bdMatchMaking::getSessionInvites(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdMatchMaking::updateSessionPlayers(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdMatchMaking::submitPerformance(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdMatchMaking::notifyJoin(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdMatchMaking::inviteToSession(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdMatchMaking::findSessionsPaged(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdMatchMaking::findSessionsByEntityIDs(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdMatchMaking::findSessionsFromIDs(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdMatchMaking::findSessionsTwoPass(service_server* server, byte_buffer* /*buffer*/) const
	{
		// TODO:
		auto reply = server->create_reply(this->task_id());
		reply.send();
	}

	void bdMatchMaking::requestSessionID(service_server* server, byte_buffer* /*buffer*/) const
	{
		// Native social-party creation requests a new ID without registering a
		// searchable match. An empty success reply leaves its session ID at zero.
		auto id = std::make_unique<bdSessionID>();
		do
		{
			utils::cryptography::random::get_data(&id->session_id, sizeof(id->session_id));
		} while (!id->session_id);

		auto reply = server->create_reply(this->task_id());
		reply.add(id);
		reply.send();
	}

	void bdMatchMaking::submitAndGetPerformance(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}

	void bdMatchMaking::initializeSession(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}

	void bdMatchMaking::commitToRankedMatch(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}

	void bdMatchMaking::clearRankedMatchCommitment(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}

	void bdMatchMaking::getRankedPlaySeasonStartMMR(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}

	void bdMatchMaking::submitRankedPlaySeasonStartMMR(service_server* server, byte_buffer* /*buffer*/) const
	{
		server->create_reply(this->task_id()).send();
	}
}
