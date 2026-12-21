if game:issingleplayer() then
	return
end

-- Both modes use Contract for ID lookups. Moonraven uses the same type
-- but has a separate slot and expiration schedule.
local function is_rotating_contract( id )
	return AchievementEngineUtils.GetTypeByID( id ) == AEPeriodicType.Contract
		and not DwDataUtils.IsSpecialZombieChallenge( id )
end

local function is_stale_expiration( offer )
	if not offer or offer.status == GameChallengeStatus.GameChallengeStatus_Available then
		return true
	end

	-- The schedule marks both expired and claimed contracts as Completed.
	-- Only the saved record distinguishes them after the active card disappears.
	local name = Engine.TableLookup( "dw/dwGameChallenges.csv", 0, offer.ID, 1 )
	return name and Engine.AE_IsContractRewardClaimed( name )
end

local stock_update = DwDataUtils._updateChallengeDataByType
DwDataUtils._updateChallengeDataByType = function ( controller, group )
	local challenges = stock_update( controller, group )
	if group ~= GameChallengeGroup.Scheduled or not challenges or #challenges == 0 then
		return challenges
	end

	for _, id in ipairs( Engine.AE_GetRecentlyExpiredAchievements( controller ) ) do
		if is_rotating_contract( id )
			and is_stale_expiration( DwDataUtils.GetScheduledChallenge( controller, id ) ) then
			Engine.AE_ResetRecentlyExpiredAchievementByID( controller, id )
		end
	end
	return challenges
end

-- A reset can fail or a notice can arrive late. A repurchased contract
-- already has an active card and must not also occupy an expired slot.
local function show_expired_contract( controller, offer )
	return not is_stale_expiration( offer ) and not DwDataUtils.IsPlayerActiveChallenge( controller, offer.ID )
end

local stock_is_expired = DwDataUtils.IsContractExpired
DwDataUtils.IsContractExpired = function ( controller, id )
	if not stock_is_expired( controller, id ) then
		return false
	end
	return not is_rotating_contract( id )
		or show_expired_contract( controller, DwDataUtils.GetScheduledChallenge( controller, id ) )
end

DwDataUtils.GetExpiredContractNum = function ( controller )
	local count = 0
	for _, id in ipairs( DwDataUtils.UpdateExpiredChallengeData( controller ) ) do
		if is_rotating_contract( id )
			and show_expired_contract( controller, DwDataUtils.GetScheduledChallenge( controller, id ) ) then
			count = count + 1
		end
	end
	return count
end

local stock_expired_challenge = DwDataUtils.GetPlayerExpiredChallenge
DwDataUtils.GetPlayerExpiredChallenge = function ( controller, id )
	local challenge = stock_expired_challenge( controller, id )
	if not challenge or not is_rotating_contract( id ) then
		return challenge
	end

	if not show_expired_contract( controller, challenge ) then
		return nil
	end

	-- The stock inventory screen reuses a scheduled offer for an expired card.
	-- A consumed offer's Completed status would play the redemption animation.
	-- Project the stock Expired UI status without changing the scheduled cache.
	local expired = {}
	for key, value in pairs( challenge ) do
		expired[key] = value
	end
	expired.status = GameChallengeStatus.GameChallengeStatus_Expired
	return expired
end
