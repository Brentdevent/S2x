#pragma once

namespace demonware
{
	class bdMLG final : public service
	{
	public:
		bdMLG();

	private:
		void isUserRegistered(service_server* server, byte_buffer* buffer) const;
	};
}
