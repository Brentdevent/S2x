#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <utility>

namespace material_parameters
{
	struct frame_key
	{
		const void* data;
		std::uint32_t number;

		bool operator==(const frame_key&) const = default;
	};

	// The native ring reuses frame storage. Require the buffer and submission number to match.
	template <typename T>
	class frame_queue
	{
	public:
		void publish(frame_key key, std::unique_ptr<T> value)
		{
			entry* free_slot{};
			for (auto& item : entries_)
			{
				if (item.key.data == key.data)
				{
					item = {key, std::move(value)};
					return;
				}

				if (!item.value)
				{
					free_slot = &item;
				}
			}

			if (free_slot)
			{
				*free_slot = {key, std::move(value)};
			}
		}

		std::unique_ptr<T> take(frame_key key)
		{
			for (auto& item : entries_)
			{
				if (item.key == key)
				{
					return std::exchange(item, {}).value;
				}
			}

			return {};
		}

	private:
		struct entry
		{
			frame_key key{};
			std::unique_ptr<T> value;
		};

		std::array<entry, 6> entries_{};
	};
}
