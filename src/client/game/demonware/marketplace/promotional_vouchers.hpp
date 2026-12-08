#pragma once

#include "collection.hpp"
#include <functional>
#include <map>
#include <optional>

namespace demonware::promotional_vouchers
{
	void remove_claimed_vouchers(std::map<std::uint32_t, marketplace_store::inventory_record>& inventory,
		const std::function<bool(const std::string&)>& has_claim_receipt);
	// Prepare the stock HQ Post before reading the first local inventory page.
	bool prepare_inbox(std::uint64_t user);
	std::optional<marketplace_collection::result> redeem(
		const marketplace_collection::request& input, std::uint64_t user);
}
