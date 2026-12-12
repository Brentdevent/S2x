if game:issingleplayer() or Engine.IsZombiesMode() or not Customization or not CamoTable then
	return
end

-- s1cacutils registers these Weapon Build Kits camos only in Zombies.
-- Keep the stock order and omit unused entries in camoTable.csv.
local zombies_camos = {
	"zom_preorder",
	"zom_twitch",
	"zom_spat_01",
	"zom_spat_02",
	"zom_spat_03",
	"zom_dlc2_rune_01",
	"zom_amp_03",
	"zom_fog_01",
	"zom_amp",
	"camo_zom_pie_01",
	"camo_zom_firework_01",
	"camo_zom_corn_cob_01",
	"zom_storm_cloud",
	"red_herring",
	"zom_basalt",
	"camo_zom_ice_01",
	"zom_stun_01"
}

-- Stock operations start at zero and Challenges uses -1.
local zombies_operation = -2
local achievements = {}
for _, ref in ipairs( zombies_camos ) do
	achievements[ref] = tonumber( Engine.TableLookup( CamoTable.File, CamoTable.Cols.Ref, ref, CamoTable.Cols.ZmAEID ) )
end

local function is_camo( category )
	return category == "Primary_Camo" or category == "Secondary_Camo"
end

local function has_camo_achievement( controller, ref )
	local id = achievements[ref]
	local achievement = id and Engine.AE_GetPlayerAchievementInfo( controller, id )
	return achievement and ( achievement.fullfilledTimes or 0 ) > 0
end

local GetCategories_og = Customization.GetCategories
Customization.GetCategories = function ( category )
	local categories = GetCategories_og( category )
	if categories and is_camo( category ) then
		-- The last category (Challenges) is the fallback when the current operation is absent.
		table.insert( categories, math.max( 1, #categories ), {
			name = "LUA_MENU_ZOMBIES_CAPS",
			operationIndex = zombies_operation
		} )
	end

	return categories
end

local function is_visible( controller, ref, unlock_all )
	local guid = InventoryUtils.GetGuidByRef( ref )
	if not guid or not InventoryUtils.IsValidGuid( guid ) or not CONDITIONS.IsItemProductionLevelEnabled( guid ) then
		return false
	end

	-- The rune camo has no inventory entitlement and stays visible while locked.
	return unlock_all or not Engine.Inventory_IsEntitlementItem( guid )
		or Engine.GetItemLockState( controller, guid ) ~= "Hidden" or has_camo_achievement( controller, ref )
end

local GetAllDefinedAndValidLootCamos_og = Customization.GetAllDefinedAndValidLootCamos
Customization.GetAllDefinedAndValidLootCamos = function ( category, class_loc, class_idx, controller, operation )
	if operation ~= zombies_operation then
		return GetAllDefinedAndValidLootCamos_og( category, class_loc, class_idx, controller, operation )
	end

	-- MP's CommonFilters drops special camos without a per-weapon MP challenge.
	local items = {}
	local unlock_all = CONDITIONS.IsSpecificDvarTrue( "709" )
	for _, ref in ipairs( zombies_camos ) do
		if is_visible( controller, ref, unlock_all ) then
			table.insert( items, { ref } )
		end
	end

	return items
end

-- The grid, preview and equip action check locks separately. Use the same
-- Weapon Build Kits achievement for all three without changing inventory.
local PushLootDataToDataModel_og = Cac.PushLootDataToDataModel
Cac.PushLootDataToDataModel = function ( category, item, model, controller )
	if is_camo( category ) and item and has_camo_achievement( controller, item.lootName ) then
		item.lockState = "Unlocked"
		item.lockStatus = ItemLockStatus.Unlocked
	end

	return PushLootDataToDataModel_og( category, item, model, controller )
end

local GetLockState_og = Customization.GetLockState
Customization.GetLockState = function ( controller, category, weapon_class, ref, guid )
	if is_camo( category ) and has_camo_achievement( controller, ref ) then
		return "Unlocked", ItemLockStatus.Unlocked
	end

	return GetLockState_og( controller, category, weapon_class, ref, guid )
end

-- GetClassItemLockState checks the base weapon first. Only substitute the
-- missing inventory reward when it reaches the earned camo itself.
local GetItemLockState_og = Cac.GetItemLockState
Cac.GetItemLockState = function ( controller, ref, ... )
	if not achievements[ref] then
		return GetItemLockState_og( controller, ref, ... )
	end

	local state, status, message = GetItemLockState_og( controller, ref, ... )
	if ( status == ItemLockStatus.InvalidIntenvoryStatus or status == ItemLockStatus.NotInInventory )
		and has_camo_achievement( controller, ref ) then
		return "Unlocked", ItemLockStatus.Unlocked, ""
	end

	return state, status, message
end
