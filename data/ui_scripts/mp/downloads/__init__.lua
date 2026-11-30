if game:issingleplayer() then
	return
end

local menu_name = "s2x_content_download"
local popup

local width, height = 1360, 380
local right, edge = 472, 1320
local backdrop_alpha = 0.77
local gold, white, muted = SWATCHES.Menus.MenuGold, SWATCHES.Menus.MenuOffWhite, 0xB8B3A7
local align_right = LUI.HorizontalAlignment.Right

local function position( element, l, r, t, b )
	element:setAnchorsAndPosition( 0, 1, 0, 1, l * _1080p, r * _1080p, t * _1080p, b * _1080p, 0 )
end

local function centered( element, l, r, t, b )
	element:setAnchorsAndPosition( 0.5, 0.5, 0.5, 0.5, ( l - width / 2 ) * _1080p,
		( r - width / 2 ) * _1080p, ( t - height / 2 ) * _1080p, ( b - height / 2 ) * _1080p, 0 )
end

local function fill( element )
	element:setAnchorsAndPosition( 0, 0, 0, 0, 0, 0, 0, 0, 0 )
end

local function set_visible( menu, visible )
	menu:setAlpha( visible and 1 or 0, 0 )

	-- The currency and lobby HUD draw above the popup. Keep their own fades intact.
	local root = Engine.GetLuiRoot()
	local foreground = root and root.persistentForeground
	if visible and foreground and not menu.hudTint then
		local r, g, b = foreground:getCurrentRGBA()
		menu.hudTint = { element = foreground, r = r, g = g, b = b }
		local brightness = 1 - backdrop_alpha
		foreground:setRGB( r * brightness, g * brightness, b * brightness )
	elseif not visible and menu.hudTint then
		local tint = menu.hudTint
		if foreground == tint.element then
			foreground:setRGB( tint.r, tint.g, tint.b )
		end
		menu.hudTint = nil
	end
end

local function rectangle( parent, l, r, t, b, color )
	local image = LUI.UIImage.new()
	position( image, l, r, t, b )
	image:setRGBFromInt( color, 0 )
	parent:addElement( image )
	return image
end

local function label( parent, l, r, t, b, size, color, bold, text, alignment )
	local element = LUI.UIText.new()
	position( element, l, r, t, b )
	element:setFont( bold and FONTS.BodyBoldFont.Font or FONTS.BodyFont.Font )
	element:setFontSize( size, 0 )
	element:setRGBFromInt( color, 0 )
	element:setHorizontalAlignment( alignment or LUI.HorizontalAlignment.Left )
	element:setVerticalAlignment( LUI.VerticalAlignment.Middle )
	element:setupAutoScaleText()
	element:setText( text or "", 0 )
	parent:addElement( element )
	return element
end

local function add_button( menu, properties, id, l, r, text, action )
	local button = LUI.MenuBuilder.BuildRegisteredType( "GenericButton", {
		controllerIndex = properties.controllerIndex,
		fontIconSet = properties.fontIconSet,
		buttonText = text,
		useSmallBorder = true
	} )
	button.id = id
	centered( button, l, r, 303, 353 )
	button.Name:setupAutoScaleText()
	button:addEventHandler( "button_action", action )
	menu:addElement( button )

	return button
end

LUI.MenuBuilder.registerPopupType( menu_name, function ( _, properties )
	properties = properties or {}
	properties.controllerIndex = properties.controllerIndex or Engine.GetFirstActiveController()

	local menu = LUI.UIGenericNavigator.new()
	fill( menu )
	menu.id = menu_name
	menu.alwaysSendMenuClose = true
	menu:hide()

	local backdrop = LUI.UIImage.new( { material = RegisterMaterial( "black" ), alpha = backdrop_alpha } )
	fill( backdrop )
	backdrop:setupFullWindowElement()
	menu:addElement( backdrop )

	local panel = LUI.UIElement.new()
	centered( panel, 0, width, 0, height )
	menu:addElement( panel )
	rectangle( panel, 0, width, 0, height, 0x171717 )
	panel:addElement( LUI.MenuBuilder.BuildRegisteredType( "generic_border", {
		inner = true, thickness = 2, border_red = 0.41, border_green = 0.40, border_blue = 0.37
	} ) )
	rectangle( panel, 430, 432, 108, 330, 0x514F49 )
	label( panel, 38, edge, 22, 82, 37, gold, true, "SESSION // DOWNLOAD" )
	menu.nameText = label( panel, 40, 411, 96, 152, 35, white, true )
	menu.kind = label( panel, 40, 411, 148, 190, 25, white )
	label( panel, 40, 156, 210, 250, 23, muted, false, "Server" )
	menu.host = label( panel, 164, 411, 210, 250, 24, white )
	label( panel, 40, 156, 254, 294, 23, muted, false, "Source" )
	menu.source = label( panel, 164, 411, 254, 294, 24, white )

	menu.activity = label( panel, right, edge - 86, 95, 152, 29, white )
	menu.percent = label( panel, edge - 84, edge, 95, 152, 29, white, true, "", align_right )
	menu.meter = LUI.UIElement.new()
	position( menu.meter, right, edge, 157, 188 )
	panel:addElement( menu.meter )
	local bar_width = edge - right
	rectangle( menu.meter, 0, bar_width, 0, 31, gold )
	rectangle( menu.meter, 2, bar_width - 2, 2, 29, 0x080808 )
	menu.bar = rectangle( menu.meter, 2, 2, 2, 29, gold )
	menu.amount = label( panel, right, right + 430, 195, 240, 25, white )
	menu.rate = label( panel, right + 435, edge, 195, 240, 24, white, false, "", align_right )
	menu.message = label( panel, right, edge, 241, 305, 24, muted )

	local function cancel()
		if menu.state and not menu.covered then
			downloads.cancel( menu.generation )
		end
		return true
	end

	menu.cancel = add_button( menu, properties, "CancelDownload", 904, edge, "Cancel", cancel )
	menu.accept = add_button( menu, properties, "AcceptDownload", right, 888, "Download & Join", function ()
		if menu.state == "confirm" and not menu.covered then
			downloads.accept( menu.generation )
		end
	end )
	menu.accept:hide()
	ACTIONS.SetInputEnabled( menu.accept, false )
	menu.accept:makeNotFocusable()
	menu.accept.navigation.right = menu.cancel
	menu.firstFocusableChild = menu.cancel
	menu:registerEventHandler( "button_secondary", cancel )

	menu:addEventHandler( "popup_active", function ()
		menu.covered = true
		set_visible( menu, false )
	end )
	local function uncover()
		if menu.covered then
			-- Let the next update restore the panel and its Cancel button together.
			menu.covered = false
			menu.state = nil
		end
	end
	menu:addEventHandler( "popup_inactive", uncover )
	menu:addEventHandler( "gain_focus", uncover )
	menu:addEventHandler( "menu_close", function ()
		set_visible( menu, false )
		if popup == menu then
			popup = nil
		end
	end )

	popup = menu
	return menu
end )

local function plain( text )
	return ( ( text or "" ):gsub( "%^%d", "" ):gsub( "[%c]", " " ) )
end

local function display_name( text )
	local name = plain( text )
	if name:match( "^[%l%d_%-]+$" ) then
		name = name:gsub( "^mp_", "" ):gsub( "[_%-]", " " )
		name = name:gsub( "(%a)([%w']*)", function ( first, rest ) return first:upper() .. rest end )
	end
	return name ~= "" and name or plain( text )
end

local function format_size( bytes )
	if bytes >= 1024 * 1024 * 1024 then
		return string.format( "%.1f GiB", bytes / ( 1024 * 1024 * 1024 ) )
	elseif bytes >= 1024 * 1024 then
		return string.format( "%.1f MiB", bytes / ( 1024 * 1024 ) )
	elseif bytes >= 1024 then
		return string.format( "%.1f KiB", bytes / 1024 )
	end
	return string.format( "%.0f B", bytes )
end

local function update_progress( menu, state )
	local total = state.bytes or 0
	local received = math.min( state.received or 0, total )
	local fraction = state.progress or 0
	menu.activity:setText( state.file ~= "" and ( "Downloading " .. state.file ) or "Starting download...", 0 )
	menu.percent:setText( string.format( "%d%%", math.floor( fraction * 100 ) ), 0 )
	position( menu.bar, 2, 2 + ( edge - right - 4 ) * fraction, 2, 29 )
	menu.amount:setText( format_size( received ) .. " / " .. format_size( total ), 0 )

	local now = Engine.GetMilliseconds()
	if not menu.sampleTime or now < menu.sampleTime then
		menu.sampleTime, menu.sampleBytes = now, received
	elseif now - menu.sampleTime >= 1000 then
		local speed = ( received - menu.sampleBytes ) * 1000 / ( now - menu.sampleTime )
		local text = ""
		if speed > 0 and received < total then
			local seconds = math.ceil( ( total - received ) / speed )
			local eta = seconds < 60 and ( seconds .. " s" ) or ( math.ceil( seconds / 60 ) .. " min" )
			text = format_size( speed ) .. "/s   ·   " .. eta .. " left"
		end
		menu.rate:setText( text, 0 )
		menu.sampleTime, menu.sampleBytes = now, received
	end
end

local function update_panel( menu, state )
	local map, mod = display_name( state.map ), display_name( state.mod )
	local both = map ~= "" and mod ~= ""
	local has_content = map ~= "" or mod ~= ""
	local kind = both and "Custom map and mod" or ( map ~= "" and "Custom map" or ( mod ~= "" and "Mod" or "" ) )
	local name = both and ( map .. " + " .. mod ) or ( map ~= "" and map or mod )
	menu.nameText:setText( has_content and name or "Session content", 0 )
	menu.kind:setText( kind, 0 )
	local host = plain( state.host )
	menu.host:setText( host ~= "" and host or "—", 0 )

	local confirm = state.state == "confirm"
	local source = "—"
	if has_content and state.bytes ~= nil and not state.needsDownload then
		source = "This PC"
	elseif state.source and state.source ~= "" then
		source = state.external and ( state.source:match( "^https?://([^/?#]+)" ) or state.source ) or "Game server"
	end
	menu.source:setText( source, 0 )

	local activity = state.message
	local amount, message = "", ""
	local accept = "Download & Join"
	if confirm then
		message = has_content and state.message or ""
		if state.needsDownload then
			activity = "Download required content?"
			if state.bytes then
				amount = "Download size   " .. format_size( state.bytes )
			elseif state.estimate then
				amount = "Up to " .. format_size( state.estimate )
			else
				amount = "You'll see the size before downloading the content."
			end
		elseif state.joinOnly then
			activity, amount, accept = "Join " .. map .. "?", "Already on this PC", "Join"
		elseif has_content then
			activity, amount, accept = "Load required content?", "Already on this PC", "Load & Join"
		else
			activity, accept = "Unload the current mod?", "Unload & Join"
		end
	elseif state.state == "error" then
		activity, message, amount = "Content unavailable", state.message, state.source or ""
	elseif state.state == "downloading" then
		local noun = both and "content" or ( map ~= "" and "map" or "mod" )
		message = "You'll join automatically when the " .. noun .. " is ready."
	end

	local amount_top = confirm and 151 or 195
	position( menu.amount, right, state.state == "downloading" and right + 430 or edge, amount_top, amount_top + 45 )
	menu.activity:setText( activity, 0 )
	menu.amount:setText( amount, 0 )
	menu.percent:setText( "", 0 )
	menu.rate:setText( "", 0 )
	menu.message:setText( message, 0 )
	menu.meter:setAlpha( state.state == "downloading" and 1 or 0, 0 )
	menu.sampleTime = nil

	menu.cancel.Name:setText( state.state == "error" and "Close" or "Cancel", 0 )
	menu.accept.Name:setText( accept, 0 )
	menu.accept:setAlpha( confirm and 1 or 0, 0 )
	ACTIONS.SetInputEnabled( menu.accept, confirm )
	menu.cancel.navigation.left = confirm and menu.accept or nil
	if menu.accept:isInFocus() then
		menu.accept:processEvent( { name = "lose_focus", immediate = true } )
	end
	ACTIONS.SetFocusable( menu.accept, confirm )
	if not menu.covered then
		set_visible( menu, true )
		menu.cancel:processEvent( { name = "gain_focus" } )
	end
end

local function is_top_menu( root, menu )
	local top = LUI.FlowManager.GetTopMenuInfo( root.flowManager.menuInfoStack, true )
	return top and top.menu == menu
end

function S2xContentUpdate( state )
	local root = Engine.GetLuiRoot()
	if not downloads or not root or not root.flowManager then
		return false
	end

	if state.state == "" then
		if popup then
			popup.state = nil
			set_visible( popup, false )
			-- Joining can temporarily replace the menu stack. Close our popup once it is on top again.
			if is_top_menu( root, popup ) then
				LUI.FlowManager.RequestLeaveMenu( popup, nil, true, Engine.GetFirstActiveController(), false )
			end
		end
		return true
	end

	if not popup then
		-- Popup requests are immediate, but Headquarters can decline one without building the menu.
		LUI.FlowManager.RequestAddMenu( nil, menu_name, true, Engine.GetFirstActiveController(), false )
	end

	local menu = popup
	if not menu or not is_top_menu( root, menu ) then
		return false
	end

	if menu.state ~= state.state or menu.generation ~= state.generation then
		update_panel( menu, state )
		menu.state, menu.generation = state.state, state.generation
	end
	if state.state == "downloading" then
		update_progress( menu, state )
	end

	return popup == menu and not menu.covered
end
