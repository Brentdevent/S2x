-- Shared tank instruments for MP maps. Gameplay and the reticle stay in GSC.
-- Opt in with stringtable,mp/tank_hud.csv and four per-player vehicle fields.
-- Each headerless row names the tank, roof MG, reload ms (50..6350 by 50)
-- and the hull, turret and shell materials. Bit 0 selects row 0 or 1.
if not game:ismultiplayer() or Engine.IsZombiesMode() then return end

local builders = LUI.MenuBuilder.m_types_build
local buildHud = builders.MPHud
if not buildHud then return end

local floor = math.floor
local seatField = "ui_raid_vehicle_target_ent_num"
local profilesFile = "mp/tank_hud.csv"

local function readProfile(slot)
    if not Engine.TableExists(profilesFile) then return nil end

    local function column(index)
        return Engine.TableLookupByRow(profilesFile, slot, index)
    end
    if slot >= Engine.TableLookupGetRowCount(profilesFile) then return nil end
    local name, mg, ms = column(0), column(1), tonumber(column(2))
    if not name or name == "" or not mg or mg == "" or not ms
        or ms < 50 or ms > 6350 or ms % 50 ~= 0 then return nil end

    local hull, turret, shell = column(3), column(4), column(5)
    if not hull or hull == "" or not turret or turret == "" or not shell or shell == "" then return nil end
    return { name = name, mg = mg, reload = ms / 50, hull = hull, turret = turret, shell = shell }
end

-- Only a seat packet can wake the HUD. Ordinary Raid entity numbers,
-- the unseated value (-1), invalid flags and spectator data are ignored.
local function seatState()
    local code = Game.GetOmnvar(seatField)
    if type(code) ~= "number" or code ~= floor(code) then return nil end
    -- Each of 180 headings has 11 flags. The high bit shows timed controls.
    local state = code - 500000
    if state < 0 or state >= 180 * 2048 then return nil end
    -- Only a roof gunner can be in cover. A bot must occupy the other seat.
    local coveredDriver = floor(state / 2) % 4 == 2
    local botWithoutCrew = floor(state / 16) % 4 == 2
    if coveredDriver or botWithoutCrew then return nil end
    if Game.GetPlayerClientnum() ~= Game.GetPlayerstateClientnum() or Game.InKillCam() then return nil end
    return state, floor(state / 1024) % 2 == 1
end

local function percent(field)
    local value = Game.GetOmnvar(field)
    if type(value) == "number" and value >= 0 and value <= 1 then return value end
end

local function gauges(profile)
    local health = percent("ui_raid_vehicle_health_percent")
    local heat = percent("ui_raid_vehicle_overheat_percent")
    local target = percent("ui_raid_vehicle_target_health_percent")
    if not health or not heat or not target then return nil end
    local cannon = floor(target * 65536 + 0.5)
    local ticks = cannon % 128
    if cannon >= 360 * 128 or ticks > profile.reload then return nil end
    return health, heat, ticks, floor(cannon / 128) - 180
end

local ivory, gold, amber, red = 0xfff6df, 0xffda73, 0xffa942, 0xff6445
local ally, empty, ink = 0x96e0ae, 0xd6d2c3, 0x100f0a

local function bounds(item, x, y, w, h)
    item:setAnchorsAndPosition(0, 1, 0, 1, x * _1080p, (x + w) * _1080p,
        y * _1080p, (y + h) * _1080p, 0)
end

local function place(parent, item, name, x, y, w, h)
    item.id = name
    bounds(item, x, y, w, h)
    parent:addElement(item)
    return item
end

local function picture(parent, name, x, y, w, h, color, alpha, material)
    local image = place(parent, LUI.UIImage.new(), name, x, y, w, h)
    if material then image:setImage(RegisterMaterial(material), 0) end
    image:setRGBFromInt(color, 0)
    image:setAlpha(alpha, 0)
    return image
end

-- S2's player-card shadow tapers to transparent on all four sides.
-- Center it on the content so the feather extends beyond the outer text.
local function shadow(parent, mid, y, width, height, opacity)
    return picture(parent, "Shadow", mid - width / 2, y - height / 2, width, height,
        ink, opacity, "shadow_hud")
end

local align = LUI.HorizontalAlignment
local function textItem(parent, name, x, y, w, size, alignment, bold)
    local text = place(parent, LUI.UIText.new(), name, x, y, w, size + 4)
    text:setFont((bold and FONTS.BodyBoldFont or FONTS.BodyFont).Font)
    text:setFontSize(size, 0)
    text:setTextStyle(CoD.TextStyle.ShadowedMore)
    text:setHorizontalAlignment(alignment or align.Left)
    text:setVerticalAlignment(LUI.VerticalAlignment.Middle)
    text:setupAutoScaleText()
    return text
end

local function label(...)
    local text = textItem(...)
    text:setAlpha(0, 0)
    local previous, tint
    return function(value, color)
        if value ~= previous then
            if value then text:setText(value, 0) end
            text:setAlpha(value and 1 or 0, 0)
            previous = value
        end
        if color ~= tint then
            text:setRGBFromInt(color or ivory, 0)
            tint = color
        end
    end
end

-- Animate only changed endpoints so a stopped gun cools to exactly zero.
local function meter(parent, name, x, y, width, height, divisions)
    local track = place(parent, LUI.UIElement.new(), name, x, y, width, height)
    picture(track, "Edge", -1, -1, width + 2, height + 2, ink, 0.72)
    picture(track, "Trough", 0, 0, width, height, ivory, 0.23)
    local fill = picture(track, "Fill", 0, 0, width, height, ivory, 0)
    for i = 1, divisions - 1 do
        picture(track, "Tick" .. i, floor(i * width / divisions), 0, 2, height, ink, 0.72)
    end
    local last, tint
    return function(value, color, reset)
        value = math.max(0, math.min(1, value))
        if last ~= value or reset then
            local duration = reset and 0 or 85
            fill:setRight(width * value * _1080p, duration)
            fill:setAlpha(value > 0 and 1 or 0, duration)
            last = value
        end
        if tint ~= color then
            fill:setRGBFromInt(color, 0)
            tint = color
        end
    end
end

-- At zero heat leave a fine rule under the labels. Fade the entire
-- segmented gauge together, including its tick marks, on the first shot.
local function heatMeter(parent, width)
    local group = place(parent, LUI.UIElement.new(), "HeatGauge", 0, 72, width, 7)
    local gauge = meter(group, "Heat", 0, 0, width, 7, 10)
    local line = picture(parent, "Cool", 0, 75, width, 2, ivory, 0)
    local active
    return function(value, color, reset)
        local warm = value > 0
        if reset or warm ~= active then
            local duration = reset and 0 or (warm and 85 or 220)
            group:setAlpha(warm and 1 or 0, duration)
            line:setAlpha(warm and 0 or 0.42, duration)
            active = warm
        end
        gauge(value, color, reset)
    end
end

local function seat(parent, name, x)
    picture(parent, name .. "Shadow", x - 1, 65, 13, 13, ink, 0.65)
    local pip = picture(parent, name .. "Rim", x, 66, 11, 11, ivory, 1)
    local hole = picture(parent, name .. "Center", x + 2, 68, 7, 7, ink, 1)
    local title = label(parent, name, x + 18, 59, 92, 18)
    local last
    return function(mine, taken, bot)
        local color = mine and gold or (taken and ally or empty)
        if color ~= last then
            pip:setRGBFromInt(color, 0)
            hole:setAlpha(taken and 0 or 1, 0)
            last = color
        end
        title(bot and "BOT" or name, color)
    end
end

-- Follow the shortest arc through the +/-180 seam when looking behind.
local function dial(image)
    local old
    return function(angle, reset)
        if old and not reset then
            angle = old + (angle - old + 180) % 360 - 180
        end
        if angle ~= old or reset then
            image:setZRotation(angle, reset and 0 or 60)
            old = angle
        end
    end
end

-- Leave a clear channel over the tip of the rotating cannon. A single
-- warning still sits on the centerline and only needs a short shadow.
local function warnings(layer, mid)
    local strip = place(layer, LUI.UIElement.new(), "Damage", mid - 224, -46, 448, 32)
    local shade = shadow(strip, 224, 16, 504, 64, 0.40)
    local tracks = label(strip, "Tracks", 0, 4, 196, 19, align.Right, true)
    local plates = label(strip, "Plates", 252, 4, 196, 19, align.Left, true)
    local single = label(strip, "Single", 0, 4, 448, 19, align.Center, true)
    local lastTrack, lastPlate
    return function(track, plate)
        if track == lastTrack and plate == lastPlate then return end
        lastTrack, lastPlate = track, plate
        strip:setAlpha((track or plate) and 1 or 0, 0)
        local width = track and plate and 504 or 264
        bounds(shade, 224 - width / 2, -16, width, 64)
        tracks(plate and track, red)
        plates(track and plate, amber)
        single(not (track and plate) and (track or plate), track and red or amber)
    end
end

-- S2 resolves the player's bindings, including mouse and gamepad glyphs.
-- Measure in the same font and screen scale that the HUD will use.
local function textWidth(text, size)
    local left, _, right = GetTextDimensions(text, FONTS.BodyBoldFont.Font,
        LUI.FontIconSet.Default, size * _1080p)
    return math.ceil((right - left) / _1080p)
end

local function binding(command, gamepad)
    local value = Engine.GetBindingForExecution(command)
    local unbound = Engine.Localize("@KEY_UNBOUND")
    if command == "+speed_throw" and (not value or value == "" or value == unbound) then
        value = Engine.GetBindingForExecution("+toggleads_throw")
    end
    if not value or value == "" then return unbound, false end
    local key = Engine.Localize(value)
    -- S2 wraps both "Space" and font icons in the same control bytes.
    -- Only the latter should keep the icon-sized box and its baseline.
    local plain = key
    if key:byte(1) == 31 and key:byte(-1) == 30 then plain = key:sub(2, -2) end
    if gamepad or (plain:byte(1) == 0xe0 and plain:byte(2) == 0xa0) then
        return key, true
    end
    return plain, false
end

local function controlRow(layer, mid)
    local row = place(layer, LUI.UIElement.new(), "Controls", mid, -52, 1, 36)
    row:setAlpha(0, 0)
    local shade = shadow(row, 0, 18, 1, 72, 0.46)
    local divider = picture(row, "Divider", 0, 8, 1, 20, gold, 0.72)
    local slots = {}
    for i = 1, 6 do
        local item = place(row, LUI.UIElement.new(), "Action" .. i, 0, 0, 1, 36)
        local cap = picture(item, "Keycap", 0, 4, 28, 28, ivory, 1, "box_2tone_9slice")
        cap:setup9SliceImage(12 * _1080p, 12 * _1080p, 0.47, 0.47)
        local key = textItem(item, "Binding", 0, 0, 28, 19, align.Center, true)
        local name = textItem(item, "Name", 0, 0, 1, 21, align.Left, true)
        name:setRGBFromInt(ivory, 0)
        slots[i] = { item = item, cap = cap, key = key, name = name }
    end

    local function layout(roof, covered, taken, bot, gamepad)
        local count, width = 0, 0
        local function add(command, title)
            local key, icon = binding(command, gamepad)
            count = count + 1
            local slot = slots[count]
            local keyWidth = icon and 30 or math.max(28, math.min(88, textWidth(key, 19) + 16))
            local titleWidth = textWidth(title, 21) + 4
            slot.key:setFontSize(icon and 26 or 19, 0)
            slot.key:setText(key, 0)
            slot.key:setRGBFromInt(icon and 0xffffff or gold, 0)
            slot.cap:setAlpha(icon and 0 or 1, 0)
            slot.name:setText(title, 0)
            slot.keyWidth, slot.titleWidth, slot.icon = keyWidth, titleWidth, icon
            width = width + keyWidth + 8 + titleWidth
        end
        if covered then
            add("+stance", "Return to MG")
        elseif roof then
            add("+attack", "Fire")
            add("+speed_throw", "Aim")
            add("+stance", "Cover")
        else
            add("+attack", "Cannon")
            add("+speed_throw", "Hull MG")
        end
        local split = count
        if not covered then add("+gostand", "View") end
        if not taken or bot then
            add("+reload", bot and (roof and "Drive" or "Take MG") or "Switch seat")
        end
        add("+activate", "Exit")

        -- Leave more space at the break between weapons and crew actions.
        -- Long custom binds share a bounded width, clear of the score HUD.
        local gap = math.max(12, math.min(25, floor((734 - width) / count)))
        local scale = math.min(1, (734 - gap * count) / width)
        width = width * scale + gap * count
        bounds(shade, -width * 0.63, -18, width * 1.26, 72)
        local x = -width / 2
        for i, slot in ipairs(slots) do
            slot.item:setAlpha(i <= count and 1 or 0, 0)
            if i <= count then
                local k, w = slot.keyWidth * scale, slot.titleWidth * scale
                local span = k + 8 * scale + w
                bounds(slot.item, x, 0, span, 36)
                bounds(slot.cap, 0, 4, k, 28)
                bounds(slot.key, 0, slot.icon and -8 or 0, k, 36)
                bounds(slot.name, span - w, 0, w, 36)
                x = x + span + gap
                if i == split then
                    bounds(divider, x, 8, 1, 20)
                    x = x + gap
                end
            end
        end
    end

    local mode, lastPad, lastDamage
    return function(show, roof, covered, taken, bot, damaged, reset)
        -- Damage can arrive during the last half-second of the fade.
        if lastDamage ~= damaged then
            bounds(row, mid, damaged and -96 or -52, 1, 36)
            lastDamage = damaged
        end
        if not show then
            if mode or reset then row:setAlpha(0, reset and 0 or 500) end
            mode = nil
            return
        end
        local current = (covered and "cover" or roof and "roof" or "driver")
            .. (bot and "bot" or taken and "full" or "open")
        local gamepad = Engine.IsGamepadEnabled()
        if reset or current ~= mode or gamepad ~= lastPad then
            layout(roof, covered, taken, bot, gamepad)
            if not mode or reset then row:setAlpha(1, 120) end
            mode, lastPad = current, gamepad
        end
    end
end

local function dashboard(layer, profile)
    -- One bottom-center anchor keeps both gauges together on wider screens.
    local width, gap, pad = 268, 56, 20
    local mid = pad + width + gap
    layer:setAnchorsAndPosition(0.5, 0.5, 1, 0, -mid * _1080p, mid * _1080p,
        -121 * _1080p, -35 * _1080p, 0)
    shadow(layer, mid, 43, mid * 2 + 156, 154, 0.36)

    local left = place(layer, LUI.UIElement.new(), "Armor", pad, 0, width, 86)
    local right = place(layer, LUI.UIElement.new(), "Armament", mid + gap, 0, width, 86)
    local hull = dial(picture(layer, "Chassis", mid - 50, -7, 100, 100, ivory, 1, profile.hull))
    local turret = dial(picture(layer, "Turret", mid - 50, -7, 100, 100, gold, 1, profile.turret))
    local name = label(left, "Model", 0, 4, width - 84, 26, align.Left, true)
    local hp = label(left, "Remaining", width - 84, 1, 84, 30, align.Right, true)
    local armor = meter(left, "Health", 0, 41, width, 10, 4)
    local driver, gunner = seat(left, "DRIVER", 0), seat(left, "GUNNER", width / 2)
    local damage = warnings(layer, mid)
    local controls = controlRow(layer, mid)

    local shellSpace, titleWidth = 37, 112
    local weapon = label(right, "Weapon", 0, 2, titleWidth, 25, align.Left, true)
    local status = label(right, "Status", titleWidth, 2, width - titleWidth - shellSpace, 25, align.Right, true)
    -- Keep the white shell legible over sunlit ground at the edge of the HUD.
    local shellShadow = picture(right, "ShellShadow", width - 24, 1, 26, 48, ink, 0, profile.shell)
    local shell = picture(right, "Shell", width - 23, 1, 22, 44, ivory, 0, profile.shell)
    local reload = meter(right, "Reload", 0, 36, width - shellSpace, 4, 1)
    local gun = label(right, "Mount", 0, 44, titleWidth, 19)
    local heatText = label(right, "HeatState", titleWidth, 44, width - titleWidth, 19, align.Right, true)
    local heatBar = heatMeter(right, width)
    local lastRole, lastReady

    return function(state, reset, hints, health, heat, ticks, gunAngle)
        local function bit(weight) return floor(state / weight) % 2 == 1 end
        local roof, covered, hot = bit(2), bit(4), bit(8)
        local other, bot, lt, rt = bit(16), bit(32), bit(64), bit(128)
        local body, ring = bit(256), bit(512)
        local role = state % 4
        reset = reset or role ~= lastRole
        lastRole = role
        hull(floor(state / 2048) * 2 - 180, reset)
        turret(gunAngle, reset)
        driver(not roof, not roof or other, roof and bot)
        gunner(roof, roof or other, not roof and bot)
        name(profile.name)
        local color = health <= 0.25 and red or (health <= 0.5 and amber or gold)
        hp(math.ceil(health * 100 - 0.0001) .. "%", color)
        armor(health, color, reset)
        damage(lt and rt and "IMMOBILIZED" or lt and "LEFT TRACK" or rt and "RIGHT TRACK",
            body and ring and "PLATES LOST" or body and "HULL PLATE LOST" or ring and "TURRET PLATE LOST")
        controls(hints, roof, covered, other, bot, lt or rt or body or ring, reset)

        local ready = ticks == 0
        if roof then
            weapon(profile.mg)
            status(covered and "IN COVER" or "MOUNTED", covered and gold or ivory)
            gun("ROOF MG")
        else
            weapon("CANNON")
            status(ready and "READY" or string.format("%.1f s", math.ceil(ticks / 2) / 10), ready and ivory or gold)
            gun("HULL MG")
        end
        if reset or ready ~= lastReady then
            local opacity = roof and 0 or (ready and 1 or 0.38)
            shellShadow:setAlpha(opacity * 0.86, 0)
            shell:setAlpha(opacity, 0)
            lastReady = ready
        end
        reload(roof and 0 or 1 - ticks / profile.reload, ready and ivory or gold, reset or ticks >= profile.reload - 2)
        local heatColor = hot and red or (heat >= 0.75 and amber or ivory)
        heatText(hot and "OVERHEATED" or "HEAT", heat == 0 and not hot and empty or heatColor)
        heatBar(heat, heatColor, reset)
    end
end

-- Keep the watcher on this HUD instance. Only allocate the dashboard and
-- its timer for an occupied seat with a profile supplied by the active map.
local function watch(hud, controller)
    local layer, draw, profile, activeSlot
    local visible, failed = false, false
    local infantry = hud.WeaponInfoWidget0
    local killCard
    local ui = DataSources.inGame.HUD

    local function show(value)
        if infantry and value then
            -- MP can restore its weapon widget when the player changes seats.
            infantry:setAlpha(0, 0)
        elseif infantry and visible then
            infantry:setAlpha(ui.visibility.weaponInfo:GetValue(controller) or 1, 0)
        end
        if value ~= visible then
            layer:setAlpha(value and 1 or 0, 0)
            visible = value
        end
    end

    local function detach()
        if not layer then return end
        show(false)
        layer:closeTree()
        layer, draw, profile, activeSlot = nil, nil, nil, nil
    end

    local tick
    local function refresh()
        local state, hints = seatState()
        if not state then
            detach()
            return
        end
        local slot = state % 2
        if layer and slot ~= activeSlot then detach() end
        if not layer then
            profile = readProfile(slot)
            if not profile then return end
            activeSlot = slot
            layer = LUI.UIElement.new()
            layer.id = "S2xTankHud"
            layer:setAlpha(0, 0)
            hud:addElement(layer)
            draw = dashboard(layer, profile)
            layer:registerEventHandler("s2x_tank_tick", tick)
            layer:addElement(LUI.UITimer.new(50, "s2x_tank_tick"))

            -- LUI dispatches obituaries to each widget separately. Stop just the
            -- card from queuing tank kills, leaving the kill feed untouched.
            if not killCard and hud.VictimPlayerCardWidget0 then
                killCard = hud.VictimPlayerCardWidget0
                killCard:addEventHandler("obituary", function()
                    return layer ~= nil and seatState() ~= nil
                end)
            end
        end

        -- An on-foot card may still be animating when we board.
        if killCard and killCard.isPlayerCardVisible then killCard:hide() end

        local enabled = not Game.GetOmnvar("ui_hide_hud") and Engine.GetDvarBool("2562")
            and not ui.paused:GetValue(controller) and not ui.scoreboardOpen:GetValue(controller)
        local health, heat, ticks, angle = gauges(profile)
        if not health then
            show(false)
            return
        end
        draw(state, not visible, hints and enabled, health, heat, ticks, angle)
        show(enabled)
    end

    tick = function()
        if failed then return end
        local ok, err = pcall(refresh)
        if not ok then
            failed = true
            detach()
            print("[Tank HUD] Instruments stopped: " .. tostring(err))
        end
    end

    hud:registerOmnvarHandler(seatField, function()
        if not layer then tick() end
    end)
    tick() -- LUI may have restarted while already seated.
end

builders.MPHud = function(menu, options, ...)
    local hud = buildHud(menu, options, ...)
    if hud and not hud.s2xTankWatcher and not Engine.IsRaidMode() then
        hud.s2xTankWatcher = true
        local ok, err = pcall(watch, hud, (options and options.controllerIndex) or 0)
        if not ok then print("[Tank HUD] Instruments unavailable: " .. tostring(err)) end
    end
    return hud
end
