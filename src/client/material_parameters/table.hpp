#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace material_parameters
{
	constexpr int entity_none = 2047;
	constexpr int first_hand = 2048;
	constexpr int selector_count = 2048;
	constexpr int image_size = 128;
	using parameter = std::array<std::uint8_t, 4>;
	using values = std::array<parameter, 2>;
	using image = std::array<std::uint8_t, image_size * image_size * 4>;

	struct controls
	{
		std::array<values, first_hand + 2> objects{};
		std::array<std::uint8_t, first_hand + 2> masks{};
		bool dirty{};

		bool set(bool view, float index, float slot, const std::array<float, 4>& input)
		{
			if (!(index >= 0 && index < (view ? 2 : entity_none)) || index != std::floor(index) ||
				(slot != 0 && slot != 1))
			{
				return false;
			}

			parameter value{};
			for (size_t i = 0; i < input.size(); ++i)
			{
				if (!(input[i] >= 0 && input[i] <= 1))
				{
					return false;
				}

				value[i] = static_cast<std::uint8_t>(input[i] * 255 + 0.5f);
			}

			const auto object = (view ? first_hand : 0) + static_cast<int>(index);
			const auto channel = static_cast<int>(slot);
			objects[object][channel] = value;
			masks[object] |= static_cast<std::uint8_t>(1 << channel);
			dirty = true;
			return true;
		}
	};

	struct ownership
	{
		// Zero means unseen. Once two different owners claim the same row it stays disabled.
		std::array<int, selector_count> owners{};

		void claim(unsigned int selector, int object)
		{
			if (selector >= owners.size())
			{
				return;
			}

			auto& owner = owners[selector];
			if (object < 0 || object >= first_hand + 2)
			{
				owner = -1;
				return;
			}

			owner = !owner || owner == object + 1 ? object + 1 : -1;
		}

		void encode(const controls& input, image& output) const
		{
			// Store the eight components in consecutive alpha bytes so sRGB views preserve their values.
			static_assert(selector_count * sizeof(values) == image_size * image_size);
			output = {};
			for (size_t i = 0; i < owners.size(); ++i)
			{
				const auto object = owners[i] - 1;
				if (object < 0 || object == entity_none || object >= static_cast<int>(input.objects.size()))
				{
					continue;
				}

				auto offset = i * sizeof(values) * 4 + 3;
				const auto& slots = input.objects[object];
				for (size_t j = 0; j < slots.size(); ++j)
				{
					// A red flag on the first texel distinguishes an explicit zero from an absent value.
					output[offset - 3] = (input.masks[object] & (1 << j)) ? 255 : 0;
					for (const auto value : slots[j])
					{
						output[offset] = value;
						offset += 4;
					}
				}
			}
		}
	};
}
