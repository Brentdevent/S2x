if game:issingleplayer() or not Engine.InFrontend() then
	return
end

-- Local CP rewards use the normal currency descriptor; stock Orders only
-- format XP, Armory Credits and Social Score.
local stock_reward = AchievementEngineUtils.GetRewardAndIcon
AchievementEngineUtils.GetRewardAndIcon = function ( reward, challenge_id )
	if reward and reward.currencyID == QuarterMasterUtils.InventoryCurrencyType.CoDPoints
		and reward.currencyAmount and reward.currencyAmount > 0 then
		return reward.currencyAmount .. " CP", "cod_points", OrderRewardLayout.Default
	end
	return stock_reward( reward, challenge_id )
end

local builders = LUI.MenuBuilder.m_types_build
local stock_button = builders.daily_orders_button
builders.daily_orders_button = function ( ... )
	local button = stock_button( ... )
	local completed = button._sequences.Completed
	button._sequences.Completed = function ()
		-- A failed claim restores Claimable, but the stock Special Order button's
		-- Completed sequence leaves the previous Loading animation running.
		button._sequences.NotLoading()
		completed()
	end
	return button
end

local stock_inventory_button = builders.periodicChallengeInventoryButton
builders.periodicChallengeInventoryButton = function ( ... )
	local button = stock_inventory_button( ... )
	local empty = button._sequences.EmptyData
	button._sequences.EmptyData = function ()
		-- A claimed slot can clear before its Redeem animation runs.
		button.LoadingIcon:AnimateSequence( "Redeem" )
		empty()
	end
	return button
end

local zombies = Engine.IsZombiesMode()
local daily_kind = zombies and GameChallengeType.GameAchievementKind_Order_Daily_ZM
	or GameChallengeType.GameAchievementKind_Order_Daily

local function daily_deadline()
	local timestamp = Engine.AE_GetNextPeriodStart( daily_kind )
	-- The engine clears the timestamp while a fetch is in progress.
	if timestamp ~= "0" then
		return Engine.EpochTimeToGameTime( timestamp )
	end
end

if not zombies then
	local stock_randomize = UpdateDailyOrderRandomization
	UpdateDailyOrderRandomization = function ( controller )
		-- The menu also rolls rewards on open. Saving an expired deadline
		-- there would advance the cycle again when the new schedule arrives.
		local deadline = daily_deadline()
		if deadline and deadline ~= "0x0" then
			return stock_randomize( controller )
		end
	end
end

local function update_schedule( scoped, controller )
	-- Stock appends specials on each population and keeps the first one.
	scoped.periodicChallengeData.specialChallenge = {}
	if zombies then
		scoped.periodicChallengeData.ActiveChallenges = {}
	else
		-- Stock filters the new daily variants as it populates the grid.
		UpdateDailyOrderRandomization( controller )
		scoped.timeRemainingDaily = daily_deadline() or "0x0"
		scoped.timeRemainingWeekly = Engine.EpochTimeToGameTime(
			Engine.AE_GetNextPeriodStart( GameChallengeType.GameAchievementKind_Order_Weekly ) )
	end
end

local fetch_state = DwDataUtils.AllChallengeDataFetchCallTracker
local menu_name = zombies and "zm_headquarters_menu" or "headquarters_menu"
local stock_menu = builders[menu_name]
builders[menu_name] = function ( menu, properties )
	local orders = stock_menu( menu, properties )
	local scoped = LUI.FlowManager.GetScopedData( orders )
	local controller = properties and properties.controllerIndex or scoped.exclusiveControllerIndex
	local stock_event = orders.m_eventHandlers.achievementEngine

	orders:registerEventHandler( "achievementEngine", function ( element, event )
		local refresh_schedule = event.eventType == AEEventType.ScheduledAchievementsFetched
		if not event.success or ( not refresh_schedule and event.eventType ~= AEEventType.PlayerAchievementsFetched ) then
			return stock_event( element, event )
		end

		-- challengeComplete requests both lists. Stock advances the tracker
		-- inside its handler, so Start marks the first reply in either order.
		local tracker = orders.updateAllChallengeDataTracker
		if tracker ~= fetch_state.None then
			refresh_schedule = tracker ~= fetch_state.Start
		end

		if refresh_schedule then
			update_schedule( scoped, controller )
		end

		-- Both callbacks populate the grids. As on menu creation, prevent the
		-- other grid from taking focus just because it populated last.
		local nav = scoped.navigationInfo
		local grid = orders[nav.gridName or ( nav.isSpecial and "specialChallengeGrid" or "challengeGrid" )]
		local other = grid == orders.specialChallengeGrid and orders.challengeGrid or orders.specialChallengeGrid
		local no_focus = other.noFocusOnPopulate
		other.noFocusOnPopulate = true
		local result = stock_event( element, event )
		other.noFocusOnPopulate = no_focus

		-- Zombies disables navigation to an empty Special Orders grid.
		local has_special = #scoped.periodicChallengeData.specialChallenge > 0
		if zombies and has_special and orders.specialChallengeGrid.m_focusable == false then
			orders.specialChallengeGrid:makeFocusable()
		end

		if refresh_schedule then
			-- A new order in the same slot doesn't change the index observed by
			-- the description, countdown and accept button.
			if grid == orders.specialChallengeGrid and not has_special then
				grid = orders.challengeGrid
				-- MP looks up the current button before its focus callback
				-- updates gridName. The Special grid has no button left.
				if not zombies then
					nav.gridName = "challengeGrid"
				end
				ACTIONS.GainFocus( grid )
			end
			grid:FocusChanged( false )
		end
		return result
	end )

	-- Every weekly reset also rotates the daily board. Check it even when
	-- a weekly card is selected.
	local function check_reset()
		-- Don't overlap an order action or add a third request to a paired fetch.
		if orders.m_inputDisabled or orders.updateAllChallengeDataTracker ~= fetch_state.None then
			return
		end

		if daily_deadline() == "0x0" then
			DwDataUtils.FetchVendorData[DwDataUtils.Vendor.Operation]( controller, GameChallengeGroup.Scheduled )
		end
	end

	orders:registerEventHandler( "s2x_order_reset", check_reset )
	orders:addElement( LUI.UITimer.new( 1000, { name = "s2x_order_reset", dispatchChildren = false } ) )
	check_reset()
	return orders
end

if not zombies then
	return
end

local stock_description = builders.daily_orders_descriptions
builders.daily_orders_descriptions = function ( ... )
	local description = stock_description( ... )
	local update_progress = description.UpdateProgressBar
	local set_countdown = description.SetCountdownTimer
	local order_kind

	description.UpdateProgressBar = function ( self, controller, order_type, ... )
		order_kind = nil
		if order_type == AEPeriodicType.DailyZM then
			order_kind = GameChallengeType.GameAchievementKind_Order_Daily_ZM
		elseif order_type == AEPeriodicType.WeeklyZM then
			order_kind = GameChallengeType.GameAchievementKind_Order_Weekly_ZM
		elseif order_type == AEPeriodicType.SpecialZM then
			order_kind = GameChallengeType.GameAchievementKind_Order_Special_ZM
		end
		return update_progress( self, controller, order_type, ... )
	end

	description.SetCountdownTimer = function ( self, controller, deadline )
		-- The stock Zombies menu hard-codes 10:00 UTC and tests the MP weekly
		-- type. Use the Achievement Engine deadline, like the MP Orders menu.
		if order_kind then
			deadline = Engine.EpochTimeToGameTime( Engine.AE_GetNextPeriodStart( order_kind ) )
		end
		return set_countdown( self, controller, deadline )
	end
	return description
end
