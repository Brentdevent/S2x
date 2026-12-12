#include <std_include.hpp>
#include "promotional_vouchers.hpp"
#include "collection_catalog.hpp"
#include "store.hpp"
#include "game/types/demonware.hpp"

#include <utils/cryptography.hpp>
#include <utils/string.hpp>

namespace demonware::promotional_vouchers
{
	namespace
	{
		using namespace game::demonware;
		struct voucher
		{
			std::uint32_t id;
			std::vector<std::uint32_t> rewards;
			bool keep_owned_rewards{};
			// Native Inventory_RedeemVoucherItem hashes the uppercase voucher_<GUID> name.
			std::string rule{collection_catalog::rule_id(utils::string::va("voucher_%X", id))};
			std::string claim_receipt{"promotions:claim:" + std::to_string(id)};
		};

		struct voucher_batch
		{
			std::string delivery_receipt;
			std::vector<voucher> vouchers;
		};

		const auto& voucher_batches()
		{
			// Each delivery receipt permanently identifies its original set of vouchers.
			static const std::array batches
			{
				voucher_batch{"promotions:beta-ambassador:delivery", {
					{0x80006E, {0x2000003, 0x2400222, 0x6632101}}, // Beta Pack
					{0x80009E, {0x2400267}}, // Ambassador Hero
					{0x8000A0, {0x2400268}}, // Ambassador Champion
					{0x8000A2, {0x2400269}}, // Ambassador Legend
					{0x8000AD, {0x2000005}}, // Ambassador emblem
				}},
				// StatsTable identifies the vouchers and cosmetics. UnlockTable column 9
				// identifies the pack item required by each cosmetic.
				voucher_batch{"promotions:divisions-endowment:delivery", {
					{0x80006C, {0x800091, 0x6003001, 0x6003003, 0x6003009, 0x600300D, 0x6003010}, true}, // Divisions
					{0x800074, {0x800093, 0x6600100, 0x2400225, 0x2000004}, true}, // Bravery
					{0x80013B, {0x80013A, 0x600002F, 0x7000096, // Fear Not pack, Monty uniform and charm
						0x24003F8, 0x24003F9, 0x2000107, 0x2000108, // Calling cards and emblems
						0x7010017, 0x7018017, 0x7019017, 0x701A017, 0x701B017,
						0x701C017, 0x701D017, 0x701E017, 0x701F017}, true}, // Viper camo and its eight class variants
				}},
				voucher_batch{"promotions:zombies-preorder:delivery", {
					{0x80007A, {0x800092, 0x600290}, true}, // Nazi Zombies Pack and the shared Geistkraft camo used by Weapon Build Kits
				}},
				voucher_batch{"promotions:special-camos:delivery", {
					{0x800084, {0x6002B0}, true}, // Bomb Voyage (Twitch Prime)
					{0x8001DF, {0x7040018}, true}, // Beachside (Days of Summer)
					{0x80020D, {0x7040021}, true}, // Redacted (Covert Storm)
					{0x80022C, {0x7040023}, true}, // Devil's Candy (Halloween Scream)
				}},
			};
			return batches;
		}

		const voucher* find_voucher_by_rule(const std::string& rule)
		{
			for (const auto& batch : voucher_batches())
			{
				const auto found = std::ranges::find(batch.vouchers, rule, &voucher::rule);
				if (found != batch.vouchers.end())
				{
					return &*found;
				}
			}
			return nullptr;
		}

		bool permanent(const marketplace_store::inventory_record& row, const std::uint64_t user)
		{
			return marketplace_store::owns_inventory(row, user) && !row.collision_field &&
				marketplace_store::is_permanent(row);
		}

		bool grant(marketplace_store::transaction& state, const std::uint32_t id,
			const std::uint64_t user, const std::uint32_t now, const bool only_if_missing)
		{
			auto row = state.get_inventory(id).value_or(marketplace_store::inventory_record{});
			if (!permanent(row, user))
			{
				return false;
			}

			if (only_if_missing && row.quantity)
			{
				return true;
			}

			if (row.quantity >= INT32_MAX)
			{
				return false;
			}

			row.item_id = id;
			row.player_id = user;
			row.account_type = "steam";
			++row.quantity;
			row.expire_date_time = UINT32_MAX;
			row.expiry_duration = INT64_MAX;
			row.mod_date_time = now;
			return state.set_inventory(row) == marketplace_store::edit_result::updated;
		}

		std::uint32_t error(const marketplace_store::transaction_status status, const std::uint32_t rejected_error)
		{
			using enum marketplace_store::transaction_status;
			if (status == committed || status == replayed)
			{
				return BD_NO_ERROR;
			}

			if (status == client_tx_conflict)
			{
				return BD_MARKETPLACE_IDEMPOTENT_REQUEST_COLLISION;
			}

			return status == marketplace_store::transaction_status::rejected ? rejected_error : BD_MARKETPLACE_STORAGE_ERROR;
		}

		marketplace_store::transaction_status deliver_batch(const voucher_batch& batch, const std::uint64_t user)
		{
			const auto saved = marketplace_store::transact_profile(batch.delivery_receipt, user, {}, {},
				[&](marketplace_store::transaction& state, std::string& receipt)
				{
					const auto now = std::time(nullptr);
					if (now <= 0 || static_cast<std::uint64_t>(now) >= UINT32_MAX)
					{
						return false;
					}

					for (const auto& row : batch.vouchers)
					{
						if (state.has_profile_receipt(row.claim_receipt))
						{
							continue;
						}

						if (!grant(state, row.id, user, static_cast<std::uint32_t>(now), true))
						{
							return false;
						}
					}

					receipt = "{}";
					return true;
				});

			return saved.status;
		}
	}

	void remove_claimed_vouchers(std::map<std::uint32_t, marketplace_store::inventory_record>& inventory,
		const std::function<bool(const std::string&)>& has_claim_receipt)
	{
		for (const auto& batch : voucher_batches())
		{
			for (const auto& row : batch.vouchers)
			{
				if (has_claim_receipt(row.claim_receipt))
				{
					inventory.erase(row.id);
				}
			}
		}
	}

	bool prepare_inbox(const std::uint64_t user)
	{
		using enum marketplace_store::transaction_status;
		if (!user)
		{
			return false;
		}

		for (const auto& batch : voucher_batches())
		{
			const auto status = deliver_batch(batch, user);
			if (status != committed && status != replayed)
			{
				// The batch is still pending. Serve the saved inventory and retry on the next first-page request.
				return status == rejected || status == capacity_exceeded || status == save_failed;
			}
		}

		return true;
	}

	std::optional<marketplace_collection::result> redeem(const marketplace_collection::request& input,
		const std::uint64_t user)
	{
		const auto* found = find_voucher_by_rule(input.rule);
		if (!found)
		{
			return {};
		}

		marketplace_collection::result output;
		if (!user)
		{
			output.error = BD_SERVICE_NOT_AVAILABLE;
			return output;
		}

		if (input.quantity != 1)
		{
			output.error = BD_MARKETPLACE_INVALID_PARAMETER;
			return output;
		}

		std::uint32_t rejected = BD_MARKETPLACE_STORAGE_ERROR;
		// Claim identity is the promotion, not the native UI's newly generated
		// ClientTx. Reopening/restarting/retrying cannot redeem it a second time.
		const auto saved = marketplace_store::transact_profile(found->claim_receipt,
			user, {}, {},
			[&](marketplace_store::transaction& state, std::string& receipt)
			{
				auto item = state.get_inventory(found->id);
				if (!item || !item->quantity)
				{
					rejected = BD_MARKETPLACE_INSUFFICIENT_ITEM_QUANTITY;
					return false;
				}

				if (!permanent(*item, user))
				{
					rejected = BD_MARKETPLACE_INVALID_PARAMETER;
					return false;
				}

				const auto now = std::time(nullptr);
				if (now <= 0 || static_cast<std::uint64_t>(now) >= UINT32_MAX)
				{
					return false;
				}

				// One-time mail is cleared completely, including manually added copies.
				item->quantity = 0;
				item->mod_date_time = static_cast<std::uint32_t>(now);
				if (state.set_inventory(*item) != marketplace_store::edit_result::updated)
				{
					return false;
				}

				auto wire = marketplace_collection::inventory_update(*item, user);
				for (const auto id : found->rewards)
				{
					if (!grant(state, id, user, static_cast<std::uint32_t>(now), found->keep_owned_rewards))
					{
						return false;
					}

					wire += marketplace_collection::inventory_update(*state.get_inventory(id), user);
				}

				receipt = "{\"reply\":\"" + utils::cryptography::base64::encode(wire) + "\"}";
				return true;
			});

		output.error = error(saved.status, rejected);
		if (output.error)
		{
			return output;
		}

		// Task 242's native completion applies these absolute rows, refreshes
		// unlocks and voucher counts, then signals the stock Post menu to clear.
		return marketplace_collection::refresh_response(saved.response_json, user);
	}
}
