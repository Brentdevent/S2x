#include <std_include.hpp>
#include "scene.hpp"

#include "game/game.hpp"
#include "game/types/rendering.hpp"

#include <utils/hook.hpp>

namespace material_parameters
{
	namespace
	{
		// MP 0x1A1C50 and 0x1A07B0 write the shader selector after the lighting handle.
		struct surface_header
		{
			int tag;
			std::uint8_t unknown04[14];
			std::uint16_t lighting_handle;
			std::uint32_t selector;
			std::uint32_t flags;
		};

		static_assert(offsetof(surface_header, selector) == 0x14);
		static_assert(sizeof(surface_header) == 0x1C);

		struct scene_object
		{
			std::uint8_t unknown00[0x68];
			const void* surfaces;
			std::int8_t lods[32];
			std::uint8_t unknown90[0x80];
			unsigned int packed;
			unsigned int flags;
			const game::DObj* object;
			std::uint8_t unknown120[0x18];
		};

		static_assert(offsetof(scene_object, surfaces) == 0x68);
		static_assert(offsetof(scene_object, lods) == 0x70);
		static_assert(offsetof(scene_object, packed) == 0x110);
		static_assert(offsetof(scene_object, object) == 0x118);
		static_assert(sizeof(scene_object) == 0x138);

		template <typename T>
		T read(const void* base, const size_t offset)
		{
			T value{};
			std::memcpy(&value, static_cast<const std::uint8_t*>(base) + offset, sizeof(value));
			return value;
		}

		int entity_index(unsigned int packed, const std::uint16_t* reverse, int index)
		{
			const auto entity = static_cast<int>((packed >> 10) & 0xFFF);
			// MP 0x87D892 allocates both reverse tables with this many entries.
			const auto count = *reinterpret_cast<const unsigned int*>(0xFE1B6AC_g);
			if (!reverse || entity >= entity_none || static_cast<unsigned int>(entity) >= count || reverse[entity] != index)
			{
				return entity_none;
			}

			return entity;
		}

		const game::XModelLodInfo* selected_lod(const game::XModelBase* base, int lod)
		{
			if (!base || !base->model || lod < 0)
			{
				return nullptr;
			}

			const bool composite = (base->flags & 0x200) != 0;
			const int count = composite ? base->part_count : 1;
			for (int i = 0; i < count; ++i)
			{
				const auto* part = composite ? reinterpret_cast<const game::XModelCompositePart*>(base->model)[i].base : base;
				if (!part || (part->flags & 0x200) || !part->model || part->model->lod_count > std::size(part->model->lods))
				{
					return nullptr;
				}

				if (lod < part->model->lod_count)
				{
					return &part->model->lods[lod];
				}

				lod -= part->model->lod_count;
			}

			return nullptr;
		}

		struct surface_list
		{
			const void* start;
			size_t size;
			ownership& owners;

			bool visit(size_t& offset, int owner, const game::XModelLodInfo* lod) const
			{
				if (!lod || offset > size || offset % 4)
				{
					return false;
				}

				for (unsigned int i = 0; i < lod->surface_count; ++i)
				{
					if (size - offset < sizeof(int))
					{
						return false;
					}

					// Hidden surfaces occupy one word. Each rigid child adds a placement (MP 0x1A0BF4).
					const int tag = read<int>(start, offset);
					if (tag == -3)
					{
						offset += 4;
						continue;
					}

					const size_t stride = tag < -3 ? 0x5C + 0x34 * (-3LL - tag) : 0x50;
					if (stride > size - offset)
					{
						return false;
					}

					owners.claim(read<surface_header>(start, offset).selector, owner);
					offset += stride;
				}

				return true;
			}

			bool visit_objects(const scene_object* objects, int count, const std::uint8_t* visible,
				const std::uint16_t* reverse) const
			{
				for (int i = 0; i < count; ++i)
				{
					const auto& entry = objects[i];
					if (!(visible[i] & 1) || !entry.object || !entry.surfaces)
					{
						continue;
					}

					auto owner = entity_index(entry.packed, reverse, i);
					const bool primary = game::mp::cg_viewModelInfo[0].model == entry.object;
					const bool secondary = game::mp::cg_viewModelInfo[1].model == entry.object;
					if (primary || secondary)
					{
						owner = primary && secondary ? entity_none : first_hand + static_cast<int>(secondary);
					}

					if (entry.object->model_count > std::size(entry.lods) || (entry.object->model_count && !entry.object->models))
					{
						return false;
					}

					auto offset = reinterpret_cast<std::uintptr_t>(entry.surfaces) - reinterpret_cast<std::uintptr_t>(start);
					for (unsigned int part = 0; part < entry.object->model_count; ++part)
					{
						if (entry.lods[part] < 0)
						{
							continue;
						}

						const auto* base = utils::hook::invoke<const game::XModelBase*>(0x7BEF60_g, entry.object, part);
						if (!visit(offset, owner, selected_lod(base, entry.lods[part])))
						{
							return false;
						}
					}
				}

				return true;
			}
		};
	}

	bool collect_owners(const void* frame, ownership& result)
	{
		// The MP scene producer (0x8AEC80) allocates from a 512 KiB buffer in four-byte units.
		const auto bytes = read<unsigned int>(frame, 0xB80);
		const int count = *game::mp::scene_model_count;
		const int object_count = *reinterpret_cast<const int*>(0x13F6764_g);
		const int extra_count = *reinterpret_cast<const int*>(0x1484378_g);
		if (bytes > 0x80000 || count < 0 || count > 0x600 || object_count < 0 || object_count > 0x600 ||
			extra_count < 0 || extra_count > 0x100)
		{
			return false;
		}

		const surface_list list{static_cast<const std::uint8_t*>(frame) + 0x102300, bytes, result};
		const auto* reverse = *reinterpret_cast<const std::uint16_t* const*>(0x14DA410_g);
		const auto* visible = reinterpret_cast<const std::uint8_t*>(0x14C9390_g);
		for (int i = 0; i < count; ++i)
		{
			const auto& model = game::mp::scene_models[i];
			if (!(visible[i] & 1) || !model.model)
			{
				continue;
			}

			const int owner = entity_index(read<unsigned int>(&model, 0x78), reverse, i);
			size_t offset = 4ull * read<unsigned int>(&model, 4);
			const auto* base = reinterpret_cast<const game::XModelBase*>(model.model);
			if (!list.visit(offset, owner, selected_lod(base, read<std::uint8_t>(&model, 1))))
			{
				return false;
			}
		}

		// Visit uncontrolled objects too. Their selectors must never inherit another object's parameters.
		return list.visit_objects(reinterpret_cast<const scene_object*>(0x13F6770_g), object_count,
			reinterpret_cast<const std::uint8_t*>(0x146B770_g), *reinterpret_cast<const std::uint16_t* const*>(0x14DA418_g)) &&
			list.visit_objects(reinterpret_cast<const scene_object*>(0x146FF78_g), extra_count,
				reinterpret_cast<const std::uint8_t*>(0x1483778_g), nullptr);
	}
}
