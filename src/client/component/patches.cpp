#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "game/game.hpp"
#include "game/string_table.hpp"

#include "console/console.hpp"
#include "dvars.hpp"

#include <utils/hook.hpp>

#include <d3d11.h>

namespace patches
{
	namespace
	{
		const char* camo_zombies_only_stub(const game::StringTable* table, const int row, const int column)
		{
			const auto* flag = utils::hook::invoke<const char*>(0x763510_g, table, row, column);
			if (std::strcmp(flag, "1") != 0)
			{
				return flag;
			}

			// Weapon Build Kits camos have both a display name and an icon.
			// Keep unnamed Zombies effects out of the multiplayer material list.
			const auto* name = game::string_table::get_cell(table, row, 2);
			const auto* icon = game::string_table::get_cell(table, row, 4);
			return name && *name && icon && *icon ? "0" : flag;
		}

		const float* camo_constant_stub(const game::Material* material, const std::uint32_t hash)
		{
			constexpr auto emissive_shader_params_1 = 0x78BA7ADFu; // emissiveShaderParams1
			constexpr auto geistkraft_mp_scale = 128.0f;

			const auto* value = utils::hook::invoke<const float*>(0x7B6540_g, material, hash);
			if (!value || hash != emissive_shader_params_1 || !material->name
				|| std::strcmp(material->name, "camo_zom_preorder_01") != 0)
			{
				return value;
			}

			// Geistkraft has no base color overlay. Boost its glow (emissiveShaderParams1.x)
			// for MP lighting. The caller copies all four floats before sharing identical buffers.
			static thread_local game::vec4_t adjusted;
			std::copy_n(value, std::size(adjusted), adjusted);
			adjusted[0] *= geistkraft_mp_scale;
			return adjusted;
		}

		void lobby_client_state_stub(utils::hook::assembler& a)
		{
			const auto no_client = a.new_label();

			// EDI is a session slot (0..47), which may exceed the client allocation.
			// Keep the full session walk and guard only the server client lookup.
			a.mov(rax, reinterpret_cast<size_t>(game::sv_maxclients.get()));
			a.cmp(edi, dword_ptr(rax));
			a.jge(no_client);
			a.mov(rax, reinterpret_cast<size_t>(game::mp::svs_clients.get()));
			a.mov(rax, qword_ptr(rax));
			a.test(rax, rax);
			a.jz(no_client);
			a.jmp(0x19A6D_g); // Original client-state comparison.

			a.bind(no_client);
			a.jmp(0x19A73_g); // Continue processing the session member.
		}

		constexpr auto occlusion_query_timeout = std::chrono::milliseconds(100);
		constexpr auto occlusion_query_failed = ~0ull;

		std::atomic_bool occlusion_queries_stalled{false};

		std::uint64_t wait_for_occlusion_query(ID3D11Query* query)
		{
			auto* context = *reinterpret_cast<ID3D11DeviceContext**>(0xF9FF80_g);
			if (!context || !query)
			{
				return occlusion_query_failed;
			}

			const auto timeout = occlusion_queries_stalled ? std::chrono::milliseconds(0) : occlusion_query_timeout;
			const auto start = std::chrono::steady_clock::now();

			while (true)
			{
				UINT64 samples{};
				const auto result = context->GetData(query, &samples, sizeof(samples), 0);
				if (result == S_OK)
				{
					if (occlusion_queries_stalled.exchange(false))
					{
						console::warn("[Patches] Occlusion queries are completing again\n");
					}

					return samples;
				}

				if (FAILED(result))
				{
					return occlusion_query_failed;
				}

				if (std::chrono::steady_clock::now() - start >= timeout)
				{
					if (!occlusion_queries_stalled.exchange(true))
					{
						console::warn("[Patches] Occlusion query did not complete within %lld ms, skipping it\n",
							static_cast<long long>(occlusion_query_timeout.count()));
					}

					return occlusion_query_failed;
				}

				Sleep(0);
			}
		}

		void occlusion_query_wait_stub(utils::hook::assembler& a)
		{
			a.mov(rcx, qword_ptr(rbp, r15, 3, 0x38));
			a.call_aligned(wait_for_occlusion_query);
			a.mov(rsi, rax);

			a.jmp(0x8F4ED5_g);
		}
	}

	class component final : public multiplayer_component
	{
	public:
		void post_thread_setup() override
		{
			// Intentionally allow multiple clients and dedicated servers in every build and mode.
			utils::hook::set(0x78A5F0_g, 0xC301B0);
		}

		void post_unpack() override
		{          
			// Skip intro's
			game::Dvar_RegisterBool("2665", true, game::DVAR_FLAG_NONE);   

			// ffcs lists the host's required fastfiles. Check each name even if its checksum is zero.
			utils::hook::nop(0xF81AC_g, 2);
			// Steam and Microsoft Store signatures can differ for the same zone.
			utils::hook::nop(0xF8211_g, 2);

			// cp still checks the package list length. Different package checksums are allowed.
			utils::hook::nop(0xF8405_g, 2);

			utils::hook::nop(0x19A66_g, 7);
			utils::hook::jump(0x19A66_g, utils::hook::assemble(lobby_client_state_stub));

			utils::hook::nop(0x8F4E66_g, 10);
			utils::hook::jump(0x8F4E66_g, utils::hook::assemble(occlusion_query_wait_stub));

			if (game::environment::is_multiplayer() && !game::environment::is_dedicated())
			{
				// Only the renderer's read of mp/camoTable.csv column 11 skips these materials.
				utils::hook::call(0x5C5857_g, camo_zombies_only_stub);

				// Adjust only the camo registration lookup, leaving the source material untouched.
				utils::hook::call(0x5C26B5_g, camo_constant_stub);
			}

			// unlock safeArea_*
			utils::hook::jump(0x46E271_g, 0x46E2B7_g);
			dvars::override::register_float("safeArea_adjusted_horizontal", 1.0f, 0.0f, 1.0f, game::DVAR_FLAG_SAVED);
			dvars::override::register_float("safeArea_adjusted_vertical", 1.0f, 0.0f, 1.0f, game::DVAR_FLAG_SAVED);
			dvars::override::register_float("safeArea_horizontal", 1.0f, 0.0f, 1.0f, game::DVAR_FLAG_SAVED);
			dvars::override::register_float("safeArea_vertical", 1.0f, 0.0f, 1.0f, game::DVAR_FLAG_SAVED);
		}
	};
}

REGISTER_COMPONENT(patches::component)
