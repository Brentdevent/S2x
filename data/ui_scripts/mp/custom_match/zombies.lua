local custom = CustomMatch
local flow = LUI.FlowManager
local builders = LUI.MenuBuilder.m_types_build
local category = "custom_maps"
local categoryIcon = "ui_arrow_right"
local invisible = "ui_invisible"

-- After a match the party keeps its map, but the new frontend has neither
-- the catalog nor the preview pixels. Match can open before Lobby or the grid.
local stockSetup = builders.MP_Game_Setup_Menu
builders.MP_Game_Setup_Menu = function ( builder, properties )
	if not Engine.GetGameIsPrivateMatch() or not custom.ReadCatalog() then
		return stockSetup( builder, properties )
	end

	local menu = stockSetup( builder, properties )
	-- Stock setup only inserts Mode before Map when the party has DLC3.
	local mapIndex = Engine.AnyoneHasSpecificDLCPack( Lobby.dlcReferenceName.dlc3 ) and 2 or 1
	custom.WatchPreview( menu.ShowcaseImage, function ()
		local list = flow.GetScopedData( menu.Nested_Button_List )
		if list and list.activeListDepth == 0 and list.activeElementIndex == mapIndex then
			return Engine.GetPartyMapName()
		end
	end )
	return menu
end

local function CanSelect( menu )
	return menu.isCustomMatch and not menu.isShatteredPlaylist and not CONDITIONS.IsZombiesShattered()
		and Engine.GetGameIsPrivateMatch() and Lobby.IsGameHost() and not Lobby.IsGameStartRequested()
end

local function SetRow( row, controller, ref, name, description, selected )
	row.mapRef:SetValue( controller, ref )
	row.name:SetValue( controller, name )
	row.mapDescription:SetValue( controller, description )
	row.disabled:SetValue( controller, false )
	row.unlockedMessage:SetValue( controller, selected and "Selected" or "" )
	row.challengeMaterial:SetValue( controller, ref == category and categoryIcon or invisible )
	row.playlistCategory:SetValue( controller, nil )
	row.playlistIndex:SetValue( controller, nil )
	row.isLocked = false
	-- A unique key also changes focus when two maps share the fallback image.
	row.mapImage:SetValue( controller, ref )
end

local function PopulateMaps( state, open )
	local returning = state.open
	state.open = open
	local current = Engine.GetPartyMapName()
	local focus = 0
	if open then
		for i, map in ipairs( state.maps ) do
			if map.map == current then
				focus = i - 1
			end
		end
		state.list:Populate( #state.maps, function ( row, index, controller )
			local map = state.maps[index + 1]
			SetRow( row, controller, map.map, Engine.Localize( map.longname ),
				Engine.Localize( map.description ), map.map == current )
		end, focus, state.controller )
	else
		local count = #state.stock
		if returning then
			focus = count
		end
		state.list:Populate( count + (#state.maps > 0 and 1 or 0), function ( row, index, controller )
			if index < count then
				state.makeStockRow( row, state.stock[index + 1], controller )
			else
				SetRow( row, controller, category, "Custom Maps", "Browse installed community maps." )
			end
		end, focus, state.controller )
	end
end

local function UpdateSubheader( menu )
	local text = menu.customMaps.open and "Select a custom map" or Engine.Localize( "LUA_MENU_SELECT_LOCATION" )
	menu.Subheader:setText( text, 0 )
end

local function PrepareList( menu, controller, catalog )
	local list = DataSources.inFrontend.ZM.MapList
	if not catalog.loose or not next( catalog.loose ) or not list._makeFunctions or not list._makeFunctions[controller] then
		return
	end

	-- Populate stores its per-controller factory. Reuse it for the original
	-- indices so stock locks, challenge icons and translations stay intact.
	local state = {
		controller = controller, list = list, makeStockRow = list._makeFunctions[controller],
		stock = {}, maps = {}, byName = {}
	}
	local count = list:GetCountValue( controller )
	for index = 0, count - 1 do
		local row = list:GetDataSourceAtIndex( index, controller )
		local ref = row.mapRef:GetValue( controller )
		-- The stock feeder also includes loose arenas declaring mappack 0.
		if not catalog.loose[ref] then
			table.insert( state.stock, index )
		end
	end
	local current = Engine.GetPartyMapName()
	if CanSelect( menu ) then
		for _, map in ipairs( catalog.maps ) do
			if map.userMap and map.available and custom.HasGameType( map, "zombies" ) then
				table.insert( state.maps, map )
				state.byName[map.map] = map
				if map.map == current or (not state.cover and map.mapimage and map.mapimage ~= "") then
					state.cover = map
				end
			end
		end
	end
	if #state.maps > 0 then
		state.cover = state.cover or state.maps[1]
		menu.customMaps = state
	end
	if menu.customMaps or #state.stock ~= count then
		PopulateMaps( state, state.byName[current] ~= nil )
	end
end

-- Like findgame_menu, the packaged builder captures these callbacks at
-- require time. Keep its grid, controls, animations and stock select action.
local uc = require( "s2.zm_select_map_uc" )
local preload, postload, selectMap = uc.PreLoadFunc, uc.PostLoadFunc, uc.FUNCTOR_OnGridButton
local setupEvents = uc.FUNCTOR_GameModeItemSetupEvents
uc.FUNCTOR_GameModeItemSetupEvents = function ( button, controller )
	setupEvents( button, controller )
	if not Engine.GetGameIsPrivateMatch() then
		return
	end

	-- The stock grid restores the previous row's icon alpha on repopulation.
	-- A button that used to show a Survival skull may now have no icon.
	local function RefreshIcon()
		local row = button:GetDataSource( controller )
		local icon = row and row.challengeMaterial:GetValue( controller )
		local visible = icon and icon ~= "" and icon ~= invisible
		button.Icon:setScale( icon == categoryIcon and -0.5 or 0, 0 )
		button.Icon:setAlpha( visible and 1 or 0, 0 )
	end
	button:SubscribeToModelThroughElement( button, "challengeMaterial", RefreshIcon )
	button:addEventHandler( "grid_cell_populated", RefreshIcon )
end

uc.PreLoadFunc = function ( menu, controller, properties )
	local catalog
	if properties.isCustomMatch and not properties.isShatteredPlaylist and not CONDITIONS.IsZombiesShattered() then
		catalog = custom.ReadCatalog()
	end
	preload( menu, controller, properties )
	if catalog then
		PrepareList( menu, controller, catalog )
	end
end

uc.PostLoadFunc = function ( menu, controller, properties )
	local state = menu.customMaps
	if not state then
		return postload( menu, controller, properties )
	end

	-- The grid is populated in PreLoad, before the stock subheader exists.
	UpdateSubheader( menu )
	local function Back()
		if state.open then
			PopulateMaps( state, false )
			UpdateSubheader( menu )
		else
			flow.RequestLeaveMenu( menu )
		end
	end
	local helper = menu.button_helper_bar:BeginSet()
	helper:AddBackButton( nil, Back )
	helper:AddLeft( LuaButton.primary, "LUA_MENU_SELECT" )
	helper:Finish()
	menu:registerEventHandler( "button_secondary", Back )

	local function PreviewMap( row )
		local ref = row and row.mapRef:GetValue( controller )
		return ref == category and state.cover or state.byName[ref]
	end

	custom.WatchPreview( menu.Background, function ()
		local map = PreviewMap( menu.Grid:GetDataSource() )
		return map and map.map
	end, true )

	-- Stock appends "_mapselect". The custom material is already complete.
	menu.Background:SubscribeToModelThroughElement( menu.Grid, "mapImage", function ()
		local row = menu.Grid:GetDataSource()
		local image = row and row.mapImage:GetValue( controller )
		if image then
			local map = PreviewMap( row )
			-- Leave the stock blurred lobby visible when no full-screen art is available.
			image = map and custom.MapPreview( map, invisible, true ) or image .. "_mapselect"
			menu.Background:setImage( RegisterMaterial( image ), 0 )
		end
	end )
end

uc.FUNCTOR_OnGridButton = function ( button, event )
	local menu = flow.GetScopedData( button ).menu.element
	local state = menu.customMaps
	if not state then
		return selectMap( button, event )
	end
	if not CanSelect( menu ) then
		return
	end

	local ref = button:GetDataSource( event.controller ).mapRef:GetValue( event.controller )
	if not state.open then
		if ref == category then
			PopulateMaps( state, true )
			UpdateSubheader( menu )
		else
			return selectMap( button, event )
		end
		return
	end

	-- Revalidate on confirmation in case a map was removed or unmounted.
	if state.byName[ref] and custom.ReadCatalog() and custom.PrivateMap( ref ) and Lobby.RegisterCustomMap( ref ) then
		-- The native action sets the party map, publishes it and closes the grid.
		return selectMap( button, event )
	end
	Engine.PlaySound( CoD.SFX.Error )
	flow.RequestLeaveMenu( menu )
end

local previousBuilder = builders.zm_select_map
local previousModule = package.loaded["s2.zm_select_map"]
builders.zm_select_map = nil
package.loaded["s2.zm_select_map"] = nil
local ok, failure = pcall( require, "s2.zm_select_map" )
if not ok or not builders.zm_select_map then
	builders.zm_select_map = previousBuilder
	package.loaded["s2.zm_select_map"] = previousModule
	uc.PreLoadFunc, uc.PostLoadFunc, uc.FUNCTOR_OnGridButton = preload, postload, selectMap
	uc.FUNCTOR_GameModeItemSetupEvents = setupEvents
	error( ok and "Missing zm_select_map builder" or failure )
end
