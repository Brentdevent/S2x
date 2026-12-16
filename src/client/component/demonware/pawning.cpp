#include <std_include.hpp>
#include "loader/component_loader.hpp"
#include "component/scheduler.hpp"
#include "component/console/console.hpp"

#include "game/game.hpp"
#include "game/demonware/marketplace/pawn_catalog.hpp"
#include "game/demonware/marketplace/collection_catalog.hpp"
#include "game/demonware/loot/compatibility.hpp"

#include <map>
#include <utils/hook.hpp>
#include <utils/string.hpp>

namespace demonware_pawning
{
	namespace
	{
		constexpr int max_table_rows = 100000;
		constexpr int max_table_columns = 256;
		constexpr int min_table_columns = 39;
		constexpr std::size_t max_cell_length = 256;

		constexpr int key_column = 18;
		constexpr int hidden_column = 24;
		constexpr int rarity_column = 29;
		constexpr int pawnable_column = 30;
		constexpr int inventory_first_column = 35;
		constexpr int inventory_last_column = 38;

		constexpr std::uint32_t pawn_currency = 6;

		struct price_key
		{
			std::uint32_t category;
			int rarity;
			bool pawnable;

			auto operator<=>(const price_key&) const = default;
		};

		struct item_row
		{
			bool eligible{};
			std::optional<price_key> price;
		};

		struct table_copy
		{
			std::unordered_map<std::uint32_t, item_row> items;
			bool found{};
			bool invalid{};
		};

		std::string_view cell(const game::StringTable* table, const int row, const int column)
		{
			const auto* text = table->values[row * table->columnCount + column].string;
			if (!text || strnlen_s(text, max_cell_length + 1) > max_cell_length)
			{
				throw std::runtime_error("Invalid pawn cell");
			}

			return text;
		}

		bool is_valid_table(const game::StringTable* table)
		{
			return table->values && table->rowCount > 0 && table->rowCount <= max_table_rows &&
				table->columnCount >= min_table_columns && table->columnCount <= max_table_columns;
		}

		std::optional<price_key> get_price_key(const game::StringTable* table, const int row,
			const std::string_view key, const std::uint32_t id)
		{
			const auto* cells = table->values + row * table->columnCount;

			// The native reverse lookup (0x763560) checks the lowercase hash (0x763AF0)
			// before comparing the GUID. Leave inconsistent rows to the engine.
			std::uint32_t hash{};
			for (const unsigned char c : key)
			{
				hash = hash * 31 + std::tolower(c);
			}

			const auto* rarity = cells[rarity_column].string;
			const auto* pawnable = cells[pawnable_column].string;
			if (hash != static_cast<std::uint32_t>(cells[key_column].hash) ||
				!rarity || !pawnable || strnlen_s(rarity, max_cell_length + 1) > max_cell_length ||
				strnlen_s(pawnable, max_cell_length + 1) > max_cell_length)
			{
				return {};
			}

			// S2 MP 0x274CF0 gates on StatsTable[30] > 0, selects a pawnValues.csv
			// row by type/subtype (all in bits 16..26), then a column by rarity
			// (0x652330 reads StatsTable[29]). Keep the native lookup for each group.
			return price_key{id >> 16, std::atoi(rarity), std::atoi(pawnable) > 0};
		}

		void read_item_row(const game::StringTable* table, const int row, table_copy& copy)
		{
			const auto key = cell(table, row, key_column);

			const auto id = demonware::loot_compatibility::parse_stock_item_guid_key(key);
			if (!id)
			{
				return;
			}

			// 0x276330 excludes hidden items, 0xD0980 treats items without an inventory flag as owned
			bool inventory{};
			for (int column = inventory_first_column; column <= inventory_last_column; ++column)
			{
				inventory |= cell(table, row, column) == "1";
			}

			auto [it, inserted] = copy.items.try_emplace(*id);
			auto& item = it->second;
			item.eligible = inventory && std::atoi(cell(table, row, hidden_column).data()) <= 0;

			// Preserve last-row eligibility and query ambiguous GUIDs individually.
			item.price = item.eligible && inserted ? get_price_key(table, row, key, *id) : std::nullopt;
		}

		void copy_items(const game::XAssetHeader header, void* context)
		{
			auto& copy = *static_cast<table_copy*>(context);
			const auto* table = header.stringTable;
			if (!table || !table->name || _stricmp(table->name, "mp/statstable.csv"))
			{
				return;
			}

			try
			{
				if (copy.found || !is_valid_table(table))
				{
					throw std::runtime_error("Invalid pawn table");
				}

				copy.found = true;
				copy.items.reserve(table->rowCount);

				for (int row = 0; row < table->rowCount; ++row)
				{
					read_item_row(table, row, copy);
				}
			}
			catch (const std::exception&)
			{
				copy.invalid = true;
			}
		}

		bool is_uniform_item(const std::uint32_t id)
		{
			return ((id >> 24) & 7) == 6 && ((id >> 20) & 15) == 0;
		}

		std::uint64_t get_pawn_value(const std::uint32_t id, const std::optional<price_key>& key,
			std::map<price_key, std::uint64_t>& prices)
		{
			// Inventory_GetItemPawnValue must run on main, outside the DB enumeration lock.
			const auto lookup = [id] { return utils::hook::invoke<std::uint64_t>(0x274CF0_g, id); };
			if (!key)
			{
				return lookup();
			}

			const auto [it, inserted] = prices.try_emplace(*key);
			if (inserted)
			{
				it->second = lookup();
			}

			return it->second;
		}

		void refresh()
		{
			using namespace demonware;

			static std::shared_ptr<const loot_catalog::catalog> attempted;

			const auto source = loot_catalog::get_snapshot();
			if (!source || source == attempted)
			{
				return;
			}

			attempted = source;

			table_copy copy;
			game::DB_EnumXAssets_FastFile(game::ASSET_TYPE_STRINGTABLE, copy_items, &copy, false);
			if (!copy.found || copy.invalid || source != loot_catalog::get_snapshot())
			{
				return;
			}

			pawn_catalog::catalog result;
			result.source = source;

			// No prices survive a database revision or a mod change.
			std::map<price_key, std::uint64_t> prices;
			for (const auto& [id, row] : copy.items)
			{
				if (!row.eligible)
				{
					continue;
				}

				const auto value = get_pawn_value(id, row.price, prices);
				const auto currency = static_cast<std::uint32_t>(value);
				const auto amount = static_cast<std::uint32_t>(value >> 32);
				if (currency != pawn_currency || !amount || amount > INT32_MAX)
				{
					continue;
				}

				pawn_catalog::item item{amount, static_cast<std::uint8_t>(currency)};

				// Routing matches the native duplicate pump 0x276C20
				if (is_uniform_item(id))
				{
					item.rule = collection_catalog::rule_id(utils::string::va("Pawnable_Uniform_%X", id));
				}

				result.items.emplace(id, std::move(item));
			}

			if (source != loot_catalog::get_snapshot())
			{
				return;
			}

#ifdef DEBUG
			console::debug("[DW] pawn catalog: items=%zu\n", result.items.size());
#endif

			pawn_catalog::publish(std::move(result));
		}
	}

	class component final : public multiplayer_component
	{
	public:
		void post_unpack() override
		{
			if (!game::environment::is_dedicated())
			{
				scheduler::loop(refresh, scheduler::pipeline::main);
			}
		}
	};
}

REGISTER_COMPONENT(demonware_pawning::component)
