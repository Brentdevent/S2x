#pragma once

namespace demonware
{
	class bdRedeemableCodeService final : public service
	{
	public:
		bdRedeemableCodeService();

	private:
		void redeemCode(service_server* server, byte_buffer* buffer) const;
		void redeemPayload(service_server* server, byte_buffer* buffer) const;
	};
}
