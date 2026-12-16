#include <std_include.hpp>
#include "loader/component_loader.hpp"
#include "game/game.hpp"

#include <tomcrypt.h>
#include <utils/hook.hpp>

namespace fastfile_processing
{
	namespace
	{
#ifdef LTC_SHA256_X86
		// MP sha256_init (0x92F2D0), process (0x92F310) and done (0x92F3F0)
		// use this prefix. The size of S2's full hash union need not match ours.
		static_assert(offsetof(sha256_state, length) == 0);
		static_assert(offsetof(sha256_state, state) == 0x08);
		static_assert(offsetof(sha256_state, curlen) == 0x28);
		static_assert(offsetof(sha256_state, buf) == 0x2C);
		static_assert(sizeof(sha256_state::buf) == 64);

		int process_sha256(void* context, const unsigned char* input, const unsigned int length)
		{
			// Each call follows a fresh init. Copy only initialized fields and
			// leave finalization and the digest comparison to the engine.
			constexpr auto header = offsetof(sha256_state, buf);
			hash_state local;
			std::memcpy(&local.sha256, context, header);

			if (input && !local.sha256.curlen && sha256_x86_process(&local, input, length) == CRYPT_OK)
			{
				std::memcpy(context, &local.sha256, header + local.sha256.curlen);
				return CRYPT_OK;
			}

			return utils::hook::invoke<int>(0x92F310_g, context, input, length);
		}
#endif
	}

	class component final : public multiplayer_component
	{
	public:
		void post_unpack() override
		{
			if (game::environment::is_dedicated())
			{
				return;
			}

#ifdef LTC_SHA256_X86
			if (shani_is_supported())
			{
				// Only the two 16 KiB fastfile block paths and the post-load
				// asset hash update. Other SHA-256 users keep the native routine.
				utils::hook::call(0x4A433A_g, process_sha256);
				utils::hook::call(0x4A43EC_g, process_sha256);
				utils::hook::call(0xA7745_g, process_sha256);
			}
#endif
		}
	};
}

REGISTER_COMPONENT(fastfile_processing::component)
