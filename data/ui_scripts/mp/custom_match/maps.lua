local custom = CustomMatch
local installed = {}
local fallback = Engine.IsZombiesMode() and "buttonbg_custommatch_zm" or "menu_playlist_select_custom"

function custom.HasGameType( map, ref )
	return (" " .. (map.gametype or "") .. " "):find( " " .. ref .. " ", 1, true ) ~= nil
end

function custom.ReadCatalog()
	if not Lobby.GetCustomMatchCatalog then
		return
	end
	local catalog = Lobby.GetCustomMatchCatalog()
	installed = {}
	for _, map in ipairs( catalog.maps ) do
		if map.userMap and map.available and (not Engine.IsZombiesMode() or custom.HasGameType( map, "zombies" )) then
			installed[map.map] = map
		end
	end
	return catalog
end

function custom.MapPreview( map, fallbackImage, browser )
	if map and Lobby.GetCustomMapPreview then
		local image = Lobby.GetCustomMapPreview( map.map, map.mapimage or "", browser == true )
		if image and image ~= "" then
			return image
		end
	end
	return fallbackImage or fallback
end

-- The setup showcase queries the current party with no arguments. The lobby
-- button gets its map reference from the replicated model, including on guests.
function custom.PrivateMap( ref )
	if not Engine.GetGameIsPrivateMatch() then
		return
	end
	return installed[ref or Engine.GetPartyMapName()]
end

-- Browser focus and the selected party map can differ. Keep their live
-- materials separate and ignore completions for a row that lost focus.
function custom.WatchPreview( element, current, browser )
	local material = browser and "map_preview_browser" or "map_preview_lobby"
	element:registerEventHandler( "map_preview_ready", function ( self, event )
		if event.image == material and current() == event.mapRef and custom.PrivateMap( event.mapRef ) then
			self:setImage( RegisterMaterial( material ), 0 )
		end
	end )
end

local function OverrideMapField( api, name, getValue )
	local original = api[name]
	api[name] = function ( ... )
		local map = custom.PrivateMap( ... )
		if map then
			return getValue( map )
		end
		return original( ... )
	end
end

local function Title( map )
	return Engine.Localize( map.longname )
end

OverrideMapField( Lobby, "GetMapName", Title )
OverrideMapField( Game, "GetMapDisplayName", Title )
OverrideMapField( Lobby, "GetMapDescription", function ( map ) return map.description end )
local stockImage = Lobby.GetMapImage
OverrideMapField( Lobby, "GetMapImage", custom.MapPreview )

local builders = LUI.MenuBuilder.m_types_build
local stockButtons = builders.private_lobby_lobby_screen_buttons
builders.private_lobby_lobby_screen_buttons = function ( builder, properties )
	custom.ReadCatalog()
	local page = stockButtons( builder, properties )
	local controller = properties and properties.controllerIndex or Engine.GetFirstActiveController()
	local ref = DataSources.inFrontend.MP.lobby.mapRef
	local image = page.mapImage
	-- Stock MODIFIER_MapImageMaterial ignores its ref argument. Read the actual
	-- model here too, so a replicated change cannot reuse the previous preview.
	if image then
		custom.WatchPreview( image, function () return ref:GetValue( controller ) or Engine.GetPartyMapName() end )
		local setImage = image.setImage
		image.setImage = function ( element, material, ... )
			local name = ref:GetValue( controller )
			if name and name ~= "" and name ~= Engine.GetPartyMapName() then
				local map = custom.PrivateMap( name )
				if map then
					material = RegisterMaterial( custom.MapPreview( map ) )
				elseif custom.PrivateMap() then
					material = RegisterMaterial( MODIFIERS.CacheIconMaterial( stockImage( name ) or "ui_transparent" ) )
				end
			end
			return setImage( element, material, ... )
		end
		local map = custom.PrivateMap( ref:GetValue( controller ) )
		if map then
			setImage( image, RegisterMaterial( custom.MapPreview( map ) ), 0 )
		end
	end
	return page
end
