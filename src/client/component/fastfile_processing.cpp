#include <std_include.hpp>
#include "loader/component_loader.hpp"
#include "game/game.hpp"

#include <immintrin.h>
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

#ifdef LTC_AES_NI
		// S2 MP 0x92CBA0 updates a 16-byte little-endian counter and pad.
		// 0x92E1E0 reads the round count at schedule + 0x1E0 and only
		// uses AES-NI for ten rounds. Fastfiles use the twelve-round path.
		struct ctr_prefix
		{
			int cipher;
			int block_size;
			int pad_position;
			int mode;
			unsigned char counter[128];
			unsigned char pad[128];
			std::uint32_t encryption_keys[13][4];
			std::byte unused[0x110];
			int rounds;
		};

		static_assert(offsetof(ctr_prefix, cipher) == 0x00);
		static_assert(offsetof(ctr_prefix, block_size) == 0x04);
		static_assert(offsetof(ctr_prefix, pad_position) == 0x08);
		static_assert(offsetof(ctr_prefix, mode) == 0x0C);
		static_assert(offsetof(ctr_prefix, counter) == 0x10);
		static_assert(offsetof(ctr_prefix, pad) == 0x90);
		static_assert(offsetof(ctr_prefix, encryption_keys) == 0x110);
		static_assert(offsetof(ctr_prefix, rounds) == 0x2F0);

		int process_ctr(const unsigned char* input, unsigned char* output, const unsigned int length, ctr_prefix* state)
		{
			if (length != 0x4000 || input != output || state->cipher != 0 || state->block_size != 16 ||
				state->pad_position != 0 || state->mode != 0 || state->rounds != 12)
			{
				return utils::hook::invoke<int>(0x92CD80_g, input, output, length, state);
			}

			// Have the engine validate the cipher, consume the existing pad
			// and generate the next one. Check our result before using it.
			constexpr auto prefix = 32u;
			const auto result = utils::hook::invoke<int>(0x92CD80_g, input, output, prefix, state);
			if (result != CRYPT_OK)
			{
				return result;
			}

			__m128i keys[13];
			for (auto i = 0u; i < std::size(keys); ++i)
			{
				const auto& words = state->encryption_keys[i];
				keys[i] = _mm_set_epi32(_byteswap_ulong(words[3]), _byteswap_ulong(words[2]),
					_byteswap_ulong(words[1]), _byteswap_ulong(words[0]));
			}

			const auto encrypt_counter = [&](const __m128i counter)
			{
				auto block = _mm_xor_si128(counter, keys[0]);
				for (auto i = 1u; i < 12; ++i)
				{
					block = _mm_aesenc_si128(block, keys[i]);
				}

				return _mm_aesenclast_si128(block, keys[12]);
			};

			const auto pad = _mm_loadu_si128(reinterpret_cast<const __m128i*>(state->pad));
			const auto current = _mm_loadu_si128(reinterpret_cast<const __m128i*>(state->counter));
			if (state->pad_position != 16 || _mm_movemask_epi8(_mm_cmpeq_epi8(encrypt_counter(current), pad)) != 0xFFFF)
			{
				SecureZeroMemory(keys, sizeof(keys));
				return utils::hook::invoke<int>(0x92CD80_g, input + prefix, output + prefix, length - prefix, state);
			}

			// Keep the full little-endian counter local, including carry.
			std::uint64_t counter[2];
			std::memcpy(counter, state->counter, sizeof(counter));
			auto next_pad = pad;
			for (auto offset = prefix; offset < length; offset += 16)
			{
				if (++counter[0] == 0)
				{
					++counter[1];
				}

				next_pad = encrypt_counter(_mm_set_epi64x(counter[1], counter[0]));
				const auto block = _mm_loadu_si128(reinterpret_cast<const __m128i*>(input + offset));
				_mm_storeu_si128(reinterpret_cast<__m128i*>(output + offset), _mm_xor_si128(block, next_pad));
			}

			// Each complete block leaves pad_position at 16.
			std::memcpy(state->counter, counter, sizeof(counter));
			_mm_storeu_si128(reinterpret_cast<__m128i*>(state->pad), next_pad);
			SecureZeroMemory(keys, sizeof(keys));
			return CRYPT_OK;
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

#ifdef LTC_AES_NI
			if (aesni_is_supported())
			{
				utils::hook::call(0x4A4317_g, process_ctr);
				utils::hook::call(0x4A43C9_g, process_ctr);
			}
#endif
		}
	};
}

REGISTER_COMPONENT(fastfile_processing::component)
