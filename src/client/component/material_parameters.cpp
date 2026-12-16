#include <std_include.hpp>
#include "loader/component_loader.hpp"

#include "console/console.hpp"
#include "game/game.hpp"
#include "game/ui_scripting/execution.hpp"
#include "images/texture.hpp"
#include "material_parameters/frames.hpp"
#include "material_parameters/scene.hpp"
#include "mods.hpp"
#include "scheduler.hpp"
#include "ui_scripting.hpp"

#include <rapidjson/document.h>
#include <utils/finally.hpp>
#include <utils/hook.hpp>

namespace material_parameters
{
	namespace
	{
		using texture = Microsoft::WRL::ComPtr<ID3D11Texture2D>;

		struct submission
		{
			texture target;
			controls input;
			ownership owners;
		};

		thread_local controls* current{};
		std::mutex mutex;
		bool enabled{};
		bool reported_error{};
		unsigned int generation{};
		std::unique_ptr<submission> ready;
		frame_queue<submission> frames;
		texture previous;

		void reset()
		{
			++generation;
			reported_error = false;
			ready.reset();
			frames = {};
		}

		void install_lua_api()
		{
			{
				std::lock_guard lock(mutex);
				reset();
			}

			const auto api = ui_scripting::get_globals().get("mods").as<ui_scripting::table>();
			api["setentitymaterialparam"] = [](float entity, float slot, float x, float y, float z, float w)
			{
				return current && current->set(false, entity, slot, {x, y, z, w});
			};

			api["setviewmodelmaterialparam"] = [](float hand, float slot, float x, float y, float z, float w)
			{
				return current && current->set(true, hand, slot, {x, y, z, w});
			};
		}

		texture parameter_texture()
		{
			constexpr auto name = "s2x_instance_parameters";
			const auto* asset = static_cast<game::GfxImage*>(game::DB_FindXAssetHeader(game::ASSET_TYPE_IMAGE, name, false).data);
			if (!asset || !asset->name || std::strcmp(asset->name, name) || asset->width != image_size ||
				asset->height != image_size || images::textures::stream_count(*asset))
			{
				return {};
			}

			images::textures::graphics_lock lock;
			auto* resource = static_cast<ID3D11Resource*>(asset->texture.resource);
			if (!resource)
			{
				return {};
			}

			auto target = images::textures::texture_2d(resource);
			D3D11_TEXTURE2D_DESC desc{};
			target->GetDesc(&desc);
			if (desc.Width != image_size || desc.Height != image_size || desc.MipLevels != 1 || desc.ArraySize != 1 ||
				desc.SampleDesc.Count != 1 || desc.Usage != D3D11_USAGE_DEFAULT || !(desc.BindFlags & D3D11_BIND_SHADER_RESOURCE) ||
				(desc.BindFlags & (D3D11_BIND_RENDER_TARGET | D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_UNORDERED_ACCESS)) ||
				(desc.Format != DXGI_FORMAT_R8G8B8A8_TYPELESS && desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM &&
					desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB))
			{
				return {};
			}

			return target;
		}

		frame_key key_for(const void* frame)
		{
			// Both MP backend paths read this number from the submitted buffer (0x8E6B6B and 0x8DD9F8).
			return {frame, *reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(frame) + 0xFE290)};
		}

		std::unique_ptr<submission> read_parameters()
		{
			game::LUI_EnterCriticalSection();
			const auto leave = utils::finally(game::LUI_LeaveCriticalSection);
			if (!*game::hks::lui_lua_state)
			{
				return {};
			}

			const auto api = ui_scripting::get_globals().get("mods").as<ui_scripting::table>();
			const auto callback = api.get("onmaterialframe");
			if (!callback.is<ui_scripting::function>())
			{
				return {};
			}

			auto data = std::make_unique<submission>();
			current = &data->input;
			const auto clear = utils::finally([] { current = nullptr; });
			callback.as<ui_scripting::function>()();
			return data;
		}

		// LUI timers can run after the renderer starts drawing. Collect one complete batch before the scene.
		void prepare()
		{
			std::unique_lock lock(mutex);
			if (!enabled)
			{
				return;
			}

			if (!*game::hks::lui_lua_state || game::virtual_lobby_loaded() || !game::CL_IsLocalClientInGame(game::LOCAL_CLIENT_0))
			{
				reset();
				return;
			}

			ready.reset();
			const auto version = generation;
			lock.unlock();

			try
			{
				auto data = read_parameters();
				if (!data || !data->input.dirty)
				{
					return;
				}

				data->target = parameter_texture();
				lock.lock();
				if (version == generation && data->target)
				{
					reported_error = false;
					ready = std::move(data);
				}
			}
			catch (const std::exception& e)
			{
				lock.lock();
				if (version == generation && !reported_error)
				{
					reported_error = true;
					lock.unlock();
					console::error("[Mods] Material parameters: %s\n", e.what());
				}
			}
		}

		void submit(const void* frame)
		{
			std::lock_guard lock(mutex);
			auto data = std::move(ready);
			if (data && frame && collect_owners(frame, data->owners))
			{
				frames.publish(key_for(frame), std::move(data));
			}
		}

		BOOL submit_early(const void* frame)
		{
			submit(frame);
			return utils::hook::invoke<BOOL>(0x6760D0_g, frame);
		}

		void end_frame()
		{
			// Synchronous and late submissions don't go through the early render-thread wakeup.
			submit(*reinterpret_cast<const void* const*>(0x6DF89B0_g));
		}

		bool same_device(const texture& target, ID3D11DeviceContext* context)
		{
			Microsoft::WRL::ComPtr<ID3D11Device> device;
			Microsoft::WRL::ComPtr<ID3D11Device> owner;
			context->GetDevice(&device);
			target->GetDevice(&owner);
			return device.Get() == owner.Get();
		}

		void apply(const void* view, const void* frame)
		{
			std::unique_ptr<submission> data;
			unsigned int version;
			{
				std::lock_guard lock(mutex);
				version = generation;
				if (view == *reinterpret_cast<const void* const*>(static_cast<const std::uint8_t*>(frame) + 0xF20))
				{
					data = frames.take(key_for(frame));
				}

				if (!data && !previous)
				{
					return;
				}
			}

			// Queue the write on the immediate context in draw order. An omitted frame clears the last table.
			static constexpr image empty{};
			images::textures::graphics_lock lock;
			auto* context = images::textures::immediate_context();
			std::lock_guard guard(mutex);
			if (data && (version != generation || !same_device(data->target, context)))
			{
				data.reset();
			}

			if (previous && !same_device(previous, context))
			{
				previous.Reset();
			}

			if (previous && (!data || previous.Get() != data->target.Get()))
			{
				context->UpdateSubresource(previous.Get(), 0, nullptr, empty.data(), image_size * 4, sizeof(image));
				previous.Reset();
			}

			if (data)
			{
				static image pixels;
				data->owners.encode(data->input, pixels);
				context->UpdateSubresource(data->target.Get(), 0, nullptr, pixels.data(), image_size * 4, sizeof(image));
				previous = std::move(data->target);
			}
		}

		void draw_view(void* view, const void* frame)
		{
			try
			{
				apply(view, frame);
			}
			catch (const std::exception&)
			{
				// Retry clearing the previous image when the graphics device is available.
			}

			utils::hook::invoke<void>(0x8EB660_g, view, frame);
		}
	}

	class component final : public multiplayer_component
	{
	public:
		void post_load() override
		{
			if (game::environment::is_dedicated())
			{
				return;
			}

			mods::on_mod_changed([](const rapidjson::Value* metadata)
			{
				std::lock_guard lock(mutex);
				reset();
				enabled = metadata && metadata->IsObject() && metadata->HasMember("materialParameters") &&
					(*metadata)["materialParameters"].IsTrue();
			});
		}

		void post_unpack() override
		{
			if (game::environment::is_dedicated())
			{
				return;
			}

			auto* site = reinterpret_cast<std::uint8_t*>(0x8DE45B_g);
			auto* early = reinterpret_cast<std::uint8_t*>(0x8BECCC_g);
			if (*early != 0xE8 || utils::hook::follow_branch(early) != reinterpret_cast<void*>(0x6760D0_g) ||
				*site != 0xE8 || utils::hook::follow_branch(site) != reinterpret_cast<void*>(0x8EB660_g))
			{
				console::warn("[Mods] Unexpected render call. Material parameters disabled.\n");
				return;
			}

			ui_scripting::on_start(install_lua_api);
			scheduler::loop(prepare, scheduler::main);
			scheduler::loop(end_frame, scheduler::renderer);
			utils::hook::call(early, submit_early);
			utils::hook::call(site, draw_view);
		}
	};
}

REGISTER_COMPONENT(material_parameters::component)
