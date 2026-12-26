-- Embedded in the DLL: survives changing the mod that supplies core_mod.ff.
-- This file is installed only in the front-end VM, never in a match or HUD.
if not Engine or Engine.GetCurrentMap() ~= "core_frontend" or not CoD or not CoD.Menu then
    return
end

if not BO3StackUI then
    rawset(_G, "BO3StackUI", {})
end
local S = BO3StackUI
-- Native code runs this file only while Workshop Stack is on.
S.disabled = nil

function S.frontend()
    return Engine.GetCurrentMap() == "core_frontend"
end

function S.snapshot()
    if not S.frontend() or not require("bo3stack/state") then
        return nil
    end
    return BO3StackNativeState
end

function S.copy(items)
    local result = {}
    for _, item in ipairs(items) do
        table.insert(result, {id = item.id, title = item.title})
    end
    return result
end

function S.position(items, id)
    for index, item in ipairs(items) do
        if item.id == id then return index end
    end
end

function S.encode(items)
    local ids = {}
    for _, item in ipairs(items) do table.insert(ids, item.id) end
    return table.concat(ids, ",")
end

function S.short(value, limit)
    value = value or ""
    if #value <= limit then return value end
    return string.sub(value, 1, limit - 3) .. "..."
end

function S.hex(value)
    return (string.gsub(value, ".", function(c) return string.format("%02x", string.byte(c)) end))
end

function S.add(draft, item)
    if S.position(draft, item.id) then return false end
    table.insert(draft, {id = item.id, title = item.title})
    return true
end

function S.move(draft, id, delta)
    local index = S.position(draft, id)
    if not index or index + delta < 1 or index + delta > #draft then return false end
    local item = table.remove(draft, index)
    table.insert(draft, index + delta, item)
    return true
end

function S.moveTo(draft, id, target)
    local index = S.position(draft, id)
    if not index or not target or target < 1 or target > #draft or target == index then return false end
    local item = table.remove(draft, index)
    table.insert(draft, target, item)
    return true
end

-- Component rankings: {groupKey = {id, id, ...}}. The wire form matches the
-- native encoder: "v2;<group>,<id>+<id>;..." in the native group order.
function S.decodeRanking(encoded)
    local ranking = {}
    for row in string.gmatch(encoded or "", ";([^;]+)") do
        local key, ids = string.match(row, "^([%w_]+),(.+)$")
        if key then
            local order = {}
            for id in string.gmatch(ids, "[^+]+") do table.insert(order, id) end
            ranking[key] = order
        end
    end
    return ranking
end

function S.copyRanking(ranking)
    local result = {}
    for key, order in pairs(ranking) do
        local copy = {}
        for index, id in ipairs(order) do copy[index] = id end
        result[key] = copy
    end
    return result
end

-- Drop absent mods, empty rankings, and rankings that only repeat the start
-- of the numbered order (they change nothing).
function S.pruneRanking(ranking, draft)
    for key, order in pairs(ranking) do
        local kept = {}
        for _, id in ipairs(order) do
            if S.position(draft, id) then table.insert(kept, id) end
        end
        local plain = true
        for index, id in ipairs(kept) do
            if not draft[index] or draft[index].id ~= id then plain = false end
        end
        ranking[key] = (#kept > 0 and not plain) and kept or nil
    end
    return ranking
end

function S.encodeRanking(ranking, groups)
    local rows = {"v2"}
    for _, group in ipairs(groups) do
        local order = ranking[group.key]
        if order and #order > 0 then table.insert(rows, group.key .. "," .. table.concat(order, "+")) end
    end
    return table.concat(rows, ";")
end

-- Ranked mods first, then the rest of the draft in numbered order.
function S.effectiveOrder(ranking, key, draft)
    local result, seen = {}, {}
    for _, id in ipairs(ranking[key] or {}) do
        local index = S.position(draft, id)
        if index and not seen[id] then table.insert(result, draft[index]); seen[id] = true end
    end
    for _, item in ipairs(draft) do
        if not seen[item.id] then table.insert(result, item) end
    end
    return result
end

-- An empty settings id means "the last mod", which is BO3's default.
function S.settingsMod(draft, settings)
    if settings and settings ~= "" then
        local index = S.position(draft, settings)
        if index then return draft[index] end
    end
    return draft[#draft]
end

function S.selectionKey(draft, settings, ranking, groups)
    local copy = S.pruneRanking(S.copyRanking(ranking), draft)
    local effective = S.settingsMod(draft, settings)
    return S.encode(draft) .. "|" .. (effective and effective.id or "") .. "|" .. S.encodeRanking(copy, groups)
end

-- What the native side receives: an explicit settings id only when the player
-- picked a mod other than the default last one.
function S.selectionRequest(draft, settings, ranking, groups)
    local copy = S.pruneRanking(S.copyRanking(ranking), draft)
    local chosen = ""
    if settings and settings ~= "" and S.position(draft, settings) and draft[#draft].id ~= settings then chosen = settings end
    return S.encode(draft) .. "|" .. chosen .. "|" .. S.encodeRanking(copy, groups)
end

function S.presetRequest(request)
    if not S.frontend() or not require("bo3stack/presets/" .. request) then
        return {ok = false, message = "Presets are unavailable. Reopen the menu and try again."}
    end
    return BO3StackPresetResult
end

function S.restorePreset(preset, available)
    local restored, missing = {}, {}
    for _, item in ipairs(preset.mods) do
        local index = S.position(available, item.id)
        if index then table.insert(restored, available[index])
        else table.insert(missing, item) end
    end
    if #missing > 0 then return nil, missing end
    return S.copy(restored), missing
end

local function text(parent, value, x, y, width, size, color)
    local label = LUI.UIText.new()
    label:setLeftRight(true, false, x, x + width)
    label:setTopBottom(true, false, y, y + size)
    label:setTTF("fonts/RefrigeratorDeluxe-Regular.ttf")
    label:setAlignment(Enum.LUIAlignment.LUI_ALIGNMENT_LEFT)
    label:setText(value)
    if color then label:setRGB(color[1], color[2], color[3]) end
    parent:addElement(label)
    return label
end

-- Use the same broadcast and source values as CoD.ButtonPrompt. Listening on
-- the label leaves the menu's own input handler and child propagation intact.
local function onInputSource(label, update)
    label:registerEventHandler("input_source_changed", function(_, event)
        update(CoD.useController and event.source == 0)
    end)
    local function refresh() update(Engine.LastInput_Gamepad()) end
    refresh()
    return refresh
end

local function controllerIcon(parent, binding, x, y, menu)
    local icon = LUI.UIImage.new()
    icon:setLeftRight(true, false, x, x + 24)
    icon:setTopBottom(true, false, y, y + 24)
    -- These models are maintained by BO3's UpdateControllerBindings, including
    -- controller-type changes. Keep the stock artwork fully colored.
    icon:setMaterial(LUI.UIImage.GetCachedMaterial("uie_saturation_normal"))
    icon:setShaderVector(0, 1, 0, 0, 0)
    icon:subscribeToModel(Engine.GetModel(DataSources.Controller.getModel(), binding), function(model)
        local image = Engine.GetModelValue(model)
        if image then icon:setImage(RegisterImage(image)) end
    end)
    parent:addElement(icon)
    if not menu.bo3StackIcons then
        menu.bo3StackIcons = {}
        LUI.OverrideFunction_CallOriginalSecond(menu, "close", function(element)
            for _, image in ipairs(element.bo3StackIcons) do image:close() end
        end)
    end
    table.insert(menu.bo3StackIcons, icon)
    return icon
end

-- One hint row per input device; only the row for the last-used device shows.
-- actions: {binding image, label, width, keyboard key}.
local function inputHints(parent, actions, x, y, width, size, color)
    local keyboard = {}
    for _, action in ipairs(actions) do
        if action[4] then table.insert(keyboard, action[4] .. ": " .. action[2]) end
    end
    local keys = text(parent, table.concat(keyboard, "    "), x, y, width, size, color)
    local gamepad = LUI.UIElement.new()
    gamepad:setLeftRight(true, false, x, x + width)
    gamepad:setTopBottom(true, false, y - 4, y + 20)
    local offset = 0
    for _, action in ipairs(actions) do
        if action[1] then
            controllerIcon(gamepad, action[1], offset, 0, parent)
            text(gamepad, action[2], offset + 30, (24 - size) / 2, action[3] - 34, size, color)
            offset = offset + action[3]
        end
    end
    parent:addElement(gamepad)
    onInputSource(keys, function(usingGamepad)
        keys:setAlpha(usingGamepad and 0 or 1)
        gamepad:setAlpha(usingGamepad and 1 or 0)
    end)
end

local function panel(parent, x, y, width, height, color, alpha)
    local image = LUI.UIImage.new()
    image:setLeftRight(true, false, x, x + width)
    image:setTopBottom(true, false, y, y + height)
    image:setRGB(color[1], color[2], color[3])
    image:setAlpha(alpha or 1)
    parent:addElement(image)
    return image
end

local function button(parent, title, x, y, width, action)
    local item = LUI.UIElement.new()
    item:setLeftRight(true, false, x, x + width)
    item:setTopBottom(true, false, y, y + 38)
    item:setHandleMouse(true)
    local bg = panel(item, 0, 0, width, 38, {0.15, 0.18, 0.21})
    local label = text(item, title, 12, 10, width - 24, 18)
    item.clipsPerState = {DefaultState = {
        DefaultClip = function() bg:setRGB(0.15, 0.18, 0.21) end,
        Over = function() bg:setRGB(0.55, 0.27, 0.06) end
    }}
    item:registerEventHandler("mouseenter", function() bg:setRGB(0.55, 0.27, 0.06) end)
    item:registerEventHandler("mouseleave", function() bg:setRGB(0.15, 0.18, 0.21) end)
    -- LeftMouseUp delivers button_action to the element itself. Without this
    -- handler it bubbles mouse_left_click and activates the lobby's selection.
    item:registerEventHandler("button_action", function()
        if S.frontend() and not parent.occludedBy then action() end
        return true
    end)
    parent:addElement(item)
    item.label = label
    return item
end

-- A mouse button that also shows its keyboard key or controller icon,
-- following the last-used input device.
local function inputButton(parent, title, shortcut, binding, x, y, width, action)
    local item = button(parent, title, x, y, width, action)
    local icon = controllerIcon(item, binding, width - 34, 7, parent)
    item.title = title
    item.refreshInput = onInputSource(item.label, function(usingGamepad)
        item.label:setText(usingGamepad and item.title or item.title .. "  [" .. shortcut .. "]")
        icon:setAlpha(usingGamepad and 1 or 0)
    end)
    item.setTitle = function(value)
        item.title = value
        item.refreshInput()
    end
    return item
end

local function bind(menu, controller, key, shortcut, action, label)
    menu:AddButtonCallbackFunction(menu, controller, key, shortcut, function()
        if S.frontend() and not menu.occludedBy then action() end
        return true
    end, function(_, owner)
        CoD.Menu.SetButtonLabel(owner, key, label)
        return true
    end, false)
end

local function registerRow()
    CoD.BO3StackRow = InheritFrom(LUI.UIElement)
    CoD.BO3StackRow.new = function(menu, controller)
        local row = LUI.UIElement.new()
        row:setClass(CoD.BO3StackRow)
        row.id = "BO3StackRow"
        row:setLeftRight(true, false, 0, 548)
        row:setTopBottom(true, false, 0, 34)
        row:makeFocusable()
        row:setHandleMouse(true)
        row:setUseStencil(true)
        local bg = panel(row, 0, 0, 548, 34, {0.95, 0.43, 0.08}, 0)
        local marker = panel(row, 0, 0, 4, 34, {0.95, 0.43, 0.08}, 0)
        local label = text(row, "", 12, 6, 526, 22)
        label:linkToElementModel(row, "name", true, function(model)
            label:setText(Engine.GetModelValue(model) or "")
        end)
        -- Selected/grabbed rows keep a visible marker without focus.
        label:linkToElementModel(row, "marked", true, function(model)
            local marked = Engine.GetModelValue(model)
            marker:setAlpha(marked == 1 and 1 or 0)
            label:setRGB(1, 1, marked == 2 and 0.55 or 1)
        end)
        row.clipsPerState = {DefaultState = {
            DefaultClip = function() bg:setAlpha(0) end,
            Focus = function() bg:setAlpha(0.75) end
        }}
        -- Consume the click on this row and use its model, even if another
        -- row or pane had keyboard focus before the mouse click.
        row:registerEventHandler("button_action", function(element)
            if S.frontend() and menu.bo3StackSelectRow and not menu.occludedBy then menu.bo3StackSelectRow(element) end
            return true
        end)
        return row
    end
end

local function list(menu, controller, source, x, y, count)
    local items = LUI.UIList.new(menu, controller, 3, 0, nil, false, false, 0, 0, false, true)
    -- CoD.Menu resolves keyboard/controller focus through matching child IDs
    -- and parent fields, not just through the element's native parent link.
    items.id = source
    menu[source] = items
    items:setLeftRight(true, false, x, x + 548)
    items:setTopBottom(true, false, y, y + count * 37 - 3)
    items:makeFocusable()
    items:setWidgetType(CoD.BO3StackRow)
    items:setVerticalCount(count)
    items:setDataSource(source)
    menu:addElement(items)
    return items
end

local function baseMenu(name, controller, title, subtitle, hideSupport)
    local menu = CoD.Menu.NewForUIEditor(name)
    menu:setOwner(controller)
    menu:setLeftRight(true, true, 0, 0)
    menu:setTopBottom(true, true, 0, 0)
    menu.soundSet = "default"
    menu.buttonModel = Engine.CreateModel(Engine.GetModelForController(controller), name .. ".buttonPrompts")
    panel(menu, 0, 0, 1280, 720, {0.025, 0.035, 0.045}, 0.98)
    panel(menu, 64, 109, 1152, 2, {0.95, 0.43, 0.08})
    local state = BO3StackNativeState
    text(menu, "WORKSHOP STACK " .. (state and state.version or "") .. "  /  READY", 64, 29, 750, 16, {0.95, 0.49, 0.17})
    text(menu, title, 64, 54, 780, 36)
    local function support()
        if not menu.occludedBy then Engine.OpenURL("https://www.patreon.com/DejaBOOMcya") end
    end
    if not hideSupport then
        inputButton(menu, "SUPPORT ON PATREON", "P", "back_button_image", 872, 24, 344, support)
        text(menu, "patreon.com/DejaBOOMcya", 884, 72, 332, 18, {0.7, 0.75, 0.8})
        bind(menu, controller, Enum.LUIButton.LUI_KEY_BACK, "P", support, "Support on Patreon")
    end
    text(menu, subtitle, 64, 128, 1152, 21, {0.7, 0.75, 0.8})
    menu:registerEventHandler("gain_focus", function(self, event)
        if self.primaryList and self.primaryList:processEvent(event) then return true end
        return LUI.UIElement.gainFocus(self, event)
    end)
    LUI.OverrideFunction_CallOriginalSecond(menu, "close", function(element)
        if element.primaryList then element.primaryList:close() end
        if element.orderList then element.orderList:close() end
        Engine.UnsubscribeAndFreeModel(element.buttonModel)
    end)
    return menu
end

local function finish(menu, controller)
    menu:processEvent({name = "menu_loaded", controller = controller})
    menu:processEvent({name = "update_state", menu = menu})
    menu.primaryList:processEvent({name = "gain_focus", controller = controller})
    return menu
end

-- Two-pane focus shared by every two-list screen: keeps the remembered row,
-- moves focus between panes and ignores the focus events our own updates make.
local function panes(controller, left, right)
    local self = {pane = "left", id = nil, updating = false, lists = {left = left, right = right}}
    left.navigation = {right = right}
    right.navigation = {left = left}
    function self.focus(pane, id)
        self.updating = true
        left:processEvent({name = "lose_focus", controller = controller})
        right:processEvent({name = "lose_focus", controller = controller})
        self.pane = pane
        self.id = id
        local target = self.lists[pane]
        target:processEvent({name = "gain_focus", controller = controller})
        if id then target:findItem({id = id}, nil, true, false) end
        self.updating = false
    end
    function self.refresh(update)
        self.updating = true
        left:updateDataSource()
        right:updateDataSource()
        if update then update() end
        if self.id then self.lists[self.pane]:findItem({id = self.id}, nil, true, false) end
        self.updating = false
    end
    function self.watch(onFocus)
        for pane, target in pairs(self.lists) do
            target:registerEventHandler("list_item_gain_focus", function(element)
                if self.updating then return end
                local previous = self.id
                self.pane = pane
                self.id = CoD.SafeGetModelValue(element:getModel(), "id")
                if onFocus then onFocus(pane, self.id, previous) end
            end)
        end
    end
    return self
end

-- A destructive action asks to be pressed again; any other action cancels.
local function confirmations(status)
    local pending
    return {
        ask = function(key, message)
            if pending == key then pending = nil; return true end
            pending = key
            status:setText(message)
            return false
        end,
        cancel = function() pending = nil end
    }
end

function S.editor(controller)
    if not S.frontend() then return end
    Engine.Mods_Lists_UpdateMods()
    local state = assert(S.snapshot(), "Workshop Stack is unavailable")
    local groups = state.groups or {}
    local draft = S.copy(state.active)
    local settings = state.settings or ""
    local ranking = S.pruneRanking(S.decodeRanking(state.ranking), draft)
    local applied = S.selectionKey(state.active, settings, S.decodeRanking(state.ranking), groups)
    local busy = false
    local grabbed, grabbedFrom
    local menu = baseMenu("MenuModsLoad", controller, "BUILD YOUR MOD STACK",
        "Add mods on the left, order them on the right (1 wins), then apply once.")
    local installedTitle = text(menu, "", 64, 178, 300, 20)
    local orderTitle = text(menu, "", 668, 178, 300, 20)
    panel(menu, 64, 211, 548, 337, {0.07, 0.09, 0.11})
    panel(menu, 668, 211, 548, 337, {0.07, 0.09, 0.11})
    local empty = text(menu, "No mods selected. Add mods from the left.", 682, 235, 512, 18, {0.6, 0.65, 0.7})
    local noneInstalled = text(menu, "No Workshop mods are installed. Subscribe on Steam, then reopen.", 78, 235, 520, 18, {0.6, 0.65, 0.7})
    local status = text(menu, "", 64, 560, 1152, 19)
    local context = text(menu, "", 64, 586, 1152, 16, {0.6, 0.65, 0.7})
    local confirm = confirmations(status)
    local function rows(items, available)
        local result = {}
        local settingsMod = S.settingsMod(draft, settings)
        for _, item in ipairs(items) do
            local index = S.position(draft, item.id)
            local name
            if available then
                name = (index and "[" .. index .. "]  " or "[ + ]  ") .. S.short(item.title, 50)
            else
                local tag = settingsMod and settingsMod.id == item.id and "  (settings)" or ""
                name = tostring(index) .. ".  " .. S.short(item.title, 48 - #tag) .. tag
            end
            local marked = (not available and grabbed == item.id) and 2 or (available and index) and 1 or 0
            table.insert(result, {models = {id = item.id, name = name, marked = marked, pane = available and "left" or "right"}})
        end
        return result
    end
    DataSources.BO3StackAvailable = DataSourceHelpers.ListSetup("BO3StackAvailable", function() return rows(state.available, true) end, true)
    DataSources.BO3StackOrder = DataSourceHelpers.ListSetup("BO3StackOrder", function() return rows(draft, false) end, true)
    local available = list(menu, controller, "BO3StackAvailable", 64, 215, 9)
    local ordered = list(menu, controller, "BO3StackOrder", 668, 215, 9)
    menu.primaryList = available
    menu.orderList = ordered
    local focus = panes(controller, available, ordered)
    focus.id = state.available[1] and state.available[1].id
    local applyButton
    local function dirty()
        return S.selectionKey(draft, settings, ranking, groups) ~= applied
    end
    local function rankedGroups()
        local names = {}
        S.pruneRanking(ranking, draft)
        for _, group in ipairs(groups) do
            if ranking[group.key] then table.insert(names, group.label) end
        end
        return names
    end
    local function update(message)
        if focus.pane == "right" and #draft == 0 then
            focus.pane = "left"
            focus.id = state.available[1] and state.available[1].id
        end
        focus.refresh()
        installedTitle:setText("INSTALLED MODS  /  " .. #state.available)
        orderTitle:setText("LOAD ORDER  /  " .. #draft .. " SELECTED")
        empty:setAlpha(#draft == 0 and 1 or 0)
        noneInstalled:setAlpha(#state.available == 0 and 1 or 0)
        local changed = dirty()
        if message then status:setText(message)
        elseif grabbed then status:setText("Moving " .. S.short(draft[S.position(draft, grabbed)].title, 40) .. ": move up or down, then confirm to drop it.")
        else status:setText(changed and "Unapplied changes. Apply reloads the menu once you are finished." or "Your selection matches the loaded stack.") end
        local settingsMod = S.settingsMod(draft, settings)
        local ranked = rankedGroups()
        context:setText("Settings profile: " .. (settingsMod and S.short(settingsMod.title, 40) or "none") ..
            "    Component rankings: " .. (#ranked > 0 and table.concat(ranked, ", ") or "numbered order for all"))
        if applyButton then applyButton.setTitle(changed and "APPLY" or "UP TO DATE") end
    end
    local function focused()
        local items = focus.pane == "right" and draft or state.available
        local index = S.position(items, focus.id)
        return index and items[index]
    end
    local function drop(message)
        grabbed, grabbedFrom = nil, nil
        update(message)
    end
    local function add()
        if busy then return end
        confirm.cancel()
        local item = focused()
        if not item then return end
        if focus.pane == "right" then
            -- Confirm on a load-order row picks it up; moving focus carries it.
            if grabbed then drop("Placed at " .. S.position(draft, grabbed) .. ".")
            else grabbed, grabbedFrom = item.id, S.position(draft, item.id); update() end
            return
        end
        if S.add(draft, item) then
            update("Added " .. S.short(item.title, 40) .. " at " .. #draft .. ".")
        else
            update(S.short(item.title, 40) .. " is already number " .. S.position(draft, item.id) .. ". Use Remove to take it out.")
        end
    end
    local function remove()
        if busy then return end
        confirm.cancel()
        local selected = S.position(draft, focus.id)
        if not selected then update("Select a mod in the load order to remove it."); return end
        local title = draft[selected].title
        table.remove(draft, selected)
        if grabbed == focus.id then grabbed, grabbedFrom = nil, nil end
        if settings == focus.id then settings = "" end
        S.pruneRanking(ranking, draft)
        if focus.pane == "right" then
            local nextItem = draft[math.min(selected, #draft)]
            focus.id = nextItem and nextItem.id
        end
        update("Removed " .. S.short(title, 40) .. ".")
    end
    local function move(delta)
        if busy then return end
        confirm.cancel()
        if S.move(draft, focus.id, delta) then update() end
    end
    local function chooseSettings()
        if busy then return end
        confirm.cancel()
        local index = S.position(draft, focus.id)
        if not index then update("Select a mod in the load order to use its settings and options profile."); return end
        if settings == focus.id then
            settings = ""
            update("Settings profile follows the last mod again.")
        else
            settings = focus.id
            update("BO3 will use " .. S.short(draft[index].title, 40) .. "'s settings and options. Load order is unchanged.")
        end
    end
    local function apply()
        if busy or not S.frontend() then return end
        confirm.cancel()
        if grabbed then drop() end
        if not dirty() then update("Nothing to apply. Your selection matches the loaded stack."); return end
        busy = true
        status:setText("Applying your mod stack...")
        rawset(_G, "BO3StackApplyError", nil)
        if not require("bo3stack/apply/" .. S.selectionRequest(draft, settings, ranking, groups)) then
            busy = false
            status:setText(BO3StackApplyError or "Could not apply. A mod may be missing. Reopen this menu and try again.")
        end
    end
    local function reset()
        if busy then return end
        confirm.cancel()
        draft = S.copy(state.active)
        settings = state.settings or ""
        ranking = S.pruneRanking(S.decodeRanking(state.ranking), draft)
        grabbed, grabbedFrom = nil, nil
        update("Changes discarded. The draft matches the loaded stack.")
    end
    -- Unloads every mod and gives BO3 its own MODS menu back without a restart.
    local function turnOff(control)
        if busy or not S.frontend() then return end
        if grabbed then drop() end
        if not confirm.ask("off", "Press " .. control ..
            " again to turn off Workshop Stack and unload every mod. BO3's own MODS menu returns.") then return end
        busy = true
        status:setText("Turning off Workshop Stack...")
        rawset(_G, "BO3StackApplyError", nil)
        rawset(_G, "BO3StackDisableReloads", nil)
        if not require("bo3stack/disable") then
            busy = false
            status:setText(BO3StackApplyError or "Could not turn off Workshop Stack. Try again from the main menu.")
            return
        end
        S.disable()
        if not BO3StackDisableReloads then GoBack(menu, controller); return end
        status:setText("Workshop Stack is off. BO3 is reloading its menus...")
        -- BO3 normally rebuilds the menus within seconds; leave if it does not.
        if LUI.UITimer then
            local waited = 0
            menu:addElement(LUI.UITimer.newElementTimer(1000, false, function()
                waited = waited + 1
                if waited == 10 and S.frontend() then GoBack(menu, controller) end
            end))
        end
    end
    local function clear()
        if busy then return end
        if #draft == 0 then turnOff("Clear All"); return end
        if not confirm.ask("clear", "Remove all " .. #draft .. " mods from the draft? Press Clear All again to confirm.") then return end
        draft, settings, ranking = {}, "", {}
        grabbed, grabbedFrom = nil, nil
        update("Draft cleared. Apply to unload every mod, or press Clear All again to turn off Workshop Stack.")
    end
    local function back()
        if busy then return end
        if grabbed then
            S.moveTo(draft, grabbed, grabbedFrom)
            drop("Move cancelled.")
            return
        end
        if dirty() and not confirm.ask("back", "Discard your unapplied changes? Press Back again to leave without applying.") then return end
        GoBack(menu, controller)
    end
    local function components()
        if busy or menu.occludedBy then return end
        confirm.cancel()
        if grabbed then drop() end
        if #draft < 2 then update("Add at least two mods to rank their components."); return end
        S.componentContext = {
            draft = S.copy(draft), ranking = S.copyRanking(ranking), groups = groups,
            save = function(result)
                if busy or not S.frontend() then return end
                ranking = S.pruneRanking(result, draft)
                update("Component rankings updated in your draft. Apply when ready.")
            end
        }
        OpenPopup(menu, "BO3StackComponents", controller)
    end
    local function presets()
        if busy or menu.occludedBy then return end
        confirm.cancel()
        if grabbed then drop() end
        S.presetContext = {
            selection = S.selectionRequest(draft, settings, ranking, groups),
            count = #draft,
            restore = function(items, name, savedSettings, savedRanking)
                if busy or not S.frontend() then return end
                draft = S.copy(items)
                settings = savedSettings or ""
                ranking = S.pruneRanking(S.decodeRanking(savedRanking), draft)
                focus.pane = "right"
                focus.id = draft[1] and draft[1].id
                update("Preset loaded: " .. name .. ". Review the order, then Apply.")
            end
        }
        OpenPopup(menu, "BO3StackPresets", controller)
    end
    focus.watch(function(pane, id)
        -- Moving focus while holding a mod carries it to the focused row.
        if grabbed and pane == "right" and id ~= grabbed then
            local target = S.position(draft, id)
            if S.moveTo(draft, grabbed, target) then
                focus.id = grabbed
                update()
            end
        elseif grabbed and pane ~= "right" then
            drop("Placed at " .. S.position(draft, grabbed) .. ".")
        end
    end)
    menu.bo3StackSelectRow = function(element)
        if busy then return end
        local model = element:getModel()
        local pane = CoD.SafeGetModelValue(model, "pane")
        local id = CoD.SafeGetModelValue(model, "id")
        if pane ~= "left" and pane ~= "right" then return end
        if not S.position(pane == "right" and draft or state.available, id) then return end
        if pane == "right" then
            -- A click drops a held mod on that row, or just selects it.
            if grabbed then
                S.moveTo(draft, grabbed, S.position(draft, id))
                focus.id = grabbed
                drop("Placed at " .. S.position(draft, grabbed) .. ".")
            else
                focus.focus("right", id)
            end
            return
        end
        focus.focus("left", id)
        add()
    end
    local function switchPane(pane)
        if busy or focus.pane == pane then return end
        local items = pane == "right" and draft or state.available
        if #items == 0 then return end
        if grabbed then drop() end
        focus.focus(pane, S.position(items, focus.id) and focus.id or items[1].id)
    end
    applyButton = inputButton(menu, "APPLY", "F", "alt2_button_image", 64, 616, 172, apply)
    button(menu, "MOVE UP", 250, 616, 118, function() move(-1) end)
    button(menu, "MOVE DOWN", 382, 616, 140, function() move(1) end)
    button(menu, "REMOVE", 536, 616, 116, remove)
    button(menu, "USE SETTINGS", 666, 616, 160, chooseSettings)
    button(menu, "RESET", 840, 616, 104, reset)
    button(menu, "CLEAR ALL", 958, 616, 130, clear)
    button(menu, "BACK", 1102, 616, 114, back)
    button(menu, "TURN OFF STACK", 620, 24, 238, function() turnOff("TURN OFF STACK") end)
    inputButton(menu, "COMPONENTS", "C", "left_trigger_button_image", 376, 165, 236, components)
    inputButton(menu, "PRESETS", "O", "start_button_image", 980, 165, 236, presets)
    inputHints(menu, {
        {"primary_button_image", "add / pick up", 150, "Enter"},
        {"left_shoulder_button_image", "up", 84, "Q"},
        {"right_shoulder_button_image", "down", 100, "E"},
        {"right_stick_button_image", "remove", 120, "D"},
        {"right_trigger_button_image", "settings", 124, "S"},
        {"alt1_button_image", "reset", 104, "R"},
        {"left_stick_button_image", "clear / turn off", 160, "U"},
        {"secondary_button_image", "back", 100, "Esc"},
        {"dpad_lr_button_image", "switch list", 150, "Left/Right"}},
        64, 672, 1152, 16, {0.65, 0.7, 0.75})
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBA_PSCROSS, "ENTER", add, "Add / pick up")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_LB, "Q", function() move(-1) end, "Move up")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_RB, "E", function() move(1) end, "Move down")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_RSTICK_PRESSED, "D", remove, "Remove mod")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_RTRIG, "S", chooseSettings, "Use settings")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBY_PSTRIANGLE, "F", apply, "Apply changes")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBX_PSSQUARE, "R", reset, "Reset changes")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_LSTICK_PRESSED, "U", clear, "Clear all")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_START, "O", presets, "Presets")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_LTRIG, "C", components, "Components")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBB_PSCIRCLE, nil, back, "Back")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_LEFT, "LEFTARROW", function() switchPane("left") end, "Installed mods")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_RIGHT, "RIGHTARROW", function() switchPane("right") end, "Load order")
    menu:subscribeToModel(Engine.CreateModel(Engine.GetGlobalModel(), "ModsGlobal.update"), function()
        local latest = S.snapshot()
        if latest and not busy then
            state.available = latest.available
            update()
        end
    end, false)
    update()
    return finish(menu, controller)
end

-- Rank the selected mods per component group. A group's ranking decides which
-- mod's version of a same-named asset is active; it never removes assets.
function S.components(controller)
    if not S.frontend() then return end
    local context = assert(S.componentContext)
    S.componentContext = nil
    local draft, groups = context.draft, context.groups
    local ranking = S.copyRanking(context.ranking)
    local initial = S.encodeRanking(S.pruneRanking(S.copyRanking(ranking), draft), groups)
    local group = groups[1] and groups[1].key
    local grabbed, grabbedFrom
    local menu = baseMenu("BO3StackComponents", controller, "COMPONENT RANKINGS",
        "Pick a component group, then order which mod's version wins for it. Unranked groups follow the load order.")
    text(menu, "COMPONENT GROUPS", 64, 178, 548, 20)
    local orderTitle = text(menu, "", 668, 178, 548, 20)
    panel(menu, 64, 211, 548, 337, {0.07, 0.09, 0.11})
    panel(menu, 668, 211, 548, 337, {0.07, 0.09, 0.11})
    local detail = text(menu, "", 64, 560, 1152, 18)
    local status = text(menu, "", 64, 586, 1152, 16, {0.7, 0.75, 0.8})
    local confirm = confirmations(status)
    local function groupInfo(key)
        for _, item in ipairs(groups) do if item.key == key then return item end end
    end
    local function order()
        return S.effectiveOrder(ranking, group, draft)
    end
    local function summary(key)
        local ranked = S.pruneRanking({[key] = ranking[key]}, draft)[key]
        if not ranked then return "Load order" end
        local index = S.position(draft, ranked[1])
        return "1. " .. S.short(index and draft[index].title or ranked[1], 28)
    end
    DataSources.BO3StackGroups = DataSourceHelpers.ListSetup("BO3StackGroups", function()
        local result = {}
        for _, item in ipairs(groups) do
            local custom = S.pruneRanking({[item.key] = ranking[item.key]}, draft)[item.key]
            table.insert(result, {models = {id = item.key, pane = "left", marked = (custom and 1 or 0),
                name = item.label .. "  /  " .. summary(item.key)}})
        end
        return result
    end, true)
    DataSources.BO3StackGroupOrder = DataSourceHelpers.ListSetup("BO3StackGroupOrder", function()
        local result = {}
        for index, item in ipairs(order()) do
            local stack = S.position(draft, item.id)
            table.insert(result, {models = {id = item.id, pane = "right", marked = grabbed == item.id and 2 or 0,
                name = index .. ".  " .. S.short(item.title, 40) .. "  (load #" .. stack .. ")"}})
        end
        return result
    end, true)
    local groupList = list(menu, controller, "BO3StackGroups", 64, 215, 9)
    local orderList = list(menu, controller, "BO3StackGroupOrder", 668, 215, 9)
    menu.primaryList, menu.orderList = groupList, orderList
    local focus = panes(controller, groupList, orderList)
    focus.id = group
    local function update(message)
        focus.refresh()
        local info = groupInfo(group)
        orderTitle:setText(string.upper(info and info.label or "") .. "  /  WINNING ORDER")
        detail:setText(info and info.description or "")
        if message then status:setText(message)
        elseif grabbed then status:setText("Moving a mod in this group: move up or down, then confirm to drop it.")
        else status:setText("Unique assets from every mod always load. Same-named scripts keep lower-ranked mods' additions.") end
    end
    -- Edits always store the complete effective order; pruning on save drops
    -- rankings that match the load order.
    local function store(items)
        local ids = {}
        for _, item in ipairs(items) do table.insert(ids, item.id) end
        ranking[group] = ids
    end
    local function move(delta)
        if focus.pane ~= "right" then update("Select a mod in the winning order (right list) to move it."); return end
        confirm.cancel()
        local items = order()
        if S.move(items, focus.id, delta) then store(items); update() end
    end
    local function resetGroup()
        confirm.cancel()
        ranking[group] = nil
        grabbed = nil
        update("This group follows the load order again.")
    end
    local function resetAll()
        if not confirm.ask("all", "Reset every group to the load order? Press again to confirm.") then return end
        ranking, grabbed = {}, nil
        update("All groups follow the load order again.")
    end
    local function save()
        if grabbed then grabbed = nil end
        context.save(ranking)
        GoBack(menu, controller)
    end
    local function back()
        if grabbed then
            local items = order()
            S.moveTo(items, grabbed, grabbedFrom)
            store(items)
            grabbed = nil
            update("Move cancelled.")
            return
        end
        local current = S.encodeRanking(S.pruneRanking(S.copyRanking(ranking), draft), groups)
        if current ~= initial and not confirm.ask("back", "Discard these ranking changes? Press Back again to confirm, or Keep to save them.") then return end
        GoBack(menu, controller)
    end
    local function choose()
        confirm.cancel()
        if focus.pane == "left" then
            focus.focus("right", order()[1] and order()[1].id)
            update()
            return
        end
        if grabbed then grabbed = nil; update("Placed.")
        else grabbed, grabbedFrom = focus.id, S.position(order(), focus.id); update() end
    end
    focus.watch(function(pane, id)
        if pane == "left" then
            if grabbed then grabbed = nil end
            if id ~= group then group = id; focus.updating = true; orderList:updateDataSource(); focus.updating = false; update() end
        elseif grabbed and id ~= grabbed then
            local items = order()
            if S.moveTo(items, grabbed, S.position(items, id)) then
                store(items)
                focus.id = grabbed
                update()
            end
        end
    end)
    menu.bo3StackSelectRow = function(element)
        local model = element:getModel()
        local pane = CoD.SafeGetModelValue(model, "pane")
        local id = CoD.SafeGetModelValue(model, "id")
        if pane == "left" then
            group = id
            grabbed = nil
            focus.focus("left", id)
            update()
        elseif pane == "right" then
            if grabbed then
                local items = order()
                S.moveTo(items, grabbed, S.position(items, id))
                store(items)
                focus.id, grabbed = grabbed, nil
                update("Placed.")
            else
                focus.focus("right", id)
            end
        end
    end
    local function switchPane(pane)
        if focus.pane == pane then return end
        if grabbed then grabbed = nil end
        focus.focus(pane, pane == "left" and group or (order()[1] and order()[1].id))
        update()
    end
    inputButton(menu, "KEEP", "F", "alt2_button_image", 64, 616, 160, save)
    button(menu, "MOVE UP", 238, 616, 130, function() move(-1) end)
    button(menu, "MOVE DOWN", 382, 616, 150, function() move(1) end)
    button(menu, "RESET GROUP", 546, 616, 170, resetGroup)
    button(menu, "RESET ALL", 730, 616, 150, resetAll)
    button(menu, "BACK", 894, 616, 140, back)
    inputHints(menu, {
        {"primary_button_image", "select / pick up", 180, "Enter"},
        {"left_shoulder_button_image", "up", 84, "Q"},
        {"right_shoulder_button_image", "down", 100, "E"},
        {"alt2_button_image", "keep", 100, "F"},
        {"alt1_button_image", "reset group", 150, "R"},
        {"left_stick_button_image", "reset all", 130, "U"},
        {"secondary_button_image", "back", 100, "Esc"},
        {"dpad_lr_button_image", "switch list", 150, "Left/Right"}},
        64, 672, 1152, 16, {0.65, 0.7, 0.75})
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBA_PSCROSS, "ENTER", choose, "Select / pick up")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_LB, "Q", function() move(-1) end, "Move up")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_RB, "E", function() move(1) end, "Move down")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBY_PSTRIANGLE, "F", save, "Keep in draft")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBX_PSSQUARE, "R", resetGroup, "Reset group")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_LSTICK_PRESSED, "U", resetAll, "Reset all")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBB_PSCIRCLE, nil, back, "Back")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_LEFT, "LEFTARROW", function() switchPane("left") end, "Groups")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_RIGHT, "RIGHTARROW", function() switchPane("right") end, "Winning order")
    update()
    return finish(menu, controller)
end

-- Independent name entry avoids reusing BO3 keyboard types that also change
-- class names, server passwords or other game settings when submitted.
function S.presetName(controller)
    if not S.frontend() then return end
    local context = assert(S.presetNameContext)
    S.presetNameContext = nil
    local value = context.name
    local complete = false
    local menu = baseMenu("BO3StackPresetName", controller, context.title or "NAME YOUR PRESET",
        "Type a name, click letters, or choose letters with the controller. Up to 48 characters.", true)
    panel(menu, 64, 186, 1152, 62, {0.07, 0.09, 0.11})
    local name = text(menu, value .. "_", 80, 202, 1120, 28)
    local status = text(menu, "", 64, 560, 1152, 19)
    local selected = "A"
    local function edit(letter)
        if complete or not S.frontend() or menu.occludedBy then return end
        if letter == "BACKSPACE" then value = string.sub(value, 1, -2)
        elseif #value < 48 then value = value .. letter end
        name:setText(value .. "_")
        status:setText("")
    end
    CoD.BO3StackLetter = InheritFrom(LUI.UIElement)
    CoD.BO3StackLetter.new = function()
        local item = LUI.UIElement.new()
        item:setLeftRight(true, false, 0, 66)
        item:setTopBottom(true, false, 0, 38)
        item:setClass(CoD.BO3StackLetter)
        item:makeFocusable()
        item:setHandleMouse(true)
        local bg = panel(item, 0, 0, 66, 38, {0.15, 0.18, 0.21})
        item.label = text(item, "", 8, 10, 50, 18)
        item.clipsPerState = {DefaultState = {
            DefaultClip = function() bg:setRGB(0.15, 0.18, 0.21) end,
            Focus = function() bg:setRGB(0.55, 0.27, 0.06) end,
            Over = function() bg:setRGB(0.55, 0.27, 0.06) end
        }}
        item.label:linkToElementModel(item, "name", true, function(model) item.label:setText(Engine.GetModelValue(model) or "") end)
        item:registerEventHandler("button_action", function(element)
            edit(CoD.SafeGetModelValue(element:getModel(), "id"))
            return true
        end)
        return item
    end
    local letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_. "
    DataSources.BO3StackLetters = DataSourceHelpers.ListSetup("BO3StackLetters", function()
        local rows = {}
        for i = 1, #letters do
            local letter = string.sub(letters, i, i)
            table.insert(rows, {models = {id = letter, name = letter == " " and "SPACE" or letter}})
        end
        return rows
    end, true)
    local keys = LUI.UIList.new(menu, controller, 8, 0, nil, false, false, 0, 0, false, true)
    keys.id = "BO3StackLetters"
    menu.BO3StackLetters = keys
    keys:setLeftRight(true, false, 64, 806)
    keys:setTopBottom(true, false, 290, 478)
    keys:makeFocusable()
    keys:setWidgetType(CoD.BO3StackLetter)
    keys:setHorizontalCount(10)
    keys:setVerticalCount(4)
    keys:setDataSource("BO3StackLetters")
    keys:registerEventHandler("list_item_gain_focus", function(element) selected = CoD.SafeGetModelValue(element:getModel(), "id") end)
    menu:addElement(keys)
    menu.primaryList = keys
    local function save()
        if complete then return end
        local trimmed = string.match(value, "^%s*(.-)%s*$")
        if trimmed == "" then status:setText("Enter a name first."); return end
        local result = context.save(trimmed)
        if result.ok then complete = true; GoBack(menu, controller) else status:setText(result.message) end
    end
    local function clear() value = ""; name:setText("_") end
    inputButton(menu, "SAVE", "Enter", "alt2_button_image", 64, 616, 180, save)
    button(menu, "BACKSPACE", 258, 616, 170, function() edit("BACKSPACE") end)
    button(menu, "CLEAR NAME", 442, 616, 170, clear)
    button(menu, "CANCEL", 626, 616, 150, function() GoBack(menu, controller) end)
    inputHints(menu, {
        {"primary_button_image", "choose letter", 180, nil},
        {"alt2_button_image", "save", 110, "Enter"},
        {"alt1_button_image", "erase", 110, "Backspace"},
        {"left_stick_button_image", "clear", 110, "Delete"},
        {"secondary_button_image", "cancel", 120, "Esc"}},
        64, 672, 1152, 16, {0.65, 0.7, 0.75})
    -- BO3 also routes Enter through controller A. Handle both in one action
    -- so Enter cannot insert the highlighted letter instead of saving.
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBA_PSCROSS, "ENTER", function()
        if Engine.LastInput_Gamepad() then edit(selected) else save() end
    end, "Choose letter / save")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBY_PSTRIANGLE, nil, save, "Save")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBX_PSSQUARE, "BACKSPACE", function() edit("BACKSPACE") end, "Erase")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_LSTICK_PRESSED, "DELETE", clear, "Clear name")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBB_PSCIRCLE, nil, function() GoBack(menu, controller) end, "Cancel")
    -- Keyboard-only subscriptions keep letter keys separate from controller A/X/Y.
    for i = 1, #letters do
        local letter = string.sub(letters, i, i)
        if letter ~= "_" then
            local key = letter == " " and "SPACE" or letter == "-" and "MINUS" or letter == "." and "PERIOD" or letter
            CoD.Menu.AddKeyPressStateModel(controller, key, false)
            local keyModel = Engine.GetModel(Engine.GetModelForController(controller), "KeyPressBits." .. key)
            if keyModel then
                menu:subscribeToModel(keyModel, function(model)
                    if S.frontend() and not menu.occludedBy and CoD.BitUtility.IsBitwiseAndNonZero(Engine.GetModelValue(model), Enum.LUIButtonFlags.FLAG_DOWN) then
                        edit(letter)
                        Engine.SetModelValue(model, 0)
                    end
                end, false)
            end
        end
    end
    return finish(menu, controller)
end

function S.presets(controller)
    if not S.frontend() then return end
    local context = assert(S.presetContext)
    S.presetContext = nil
    local result = S.presetRequest("list")
    local items = result.items or {}
    local selected = items[1] and items[1].id
    local state = S.snapshot()
    local menu = baseMenu("BO3StackPresets", controller, "SAVED MOD PRESETS",
        "Save the editor draft, or load a saved stack into the editor. Apply there when ready.")
    text(menu, "PRESETS", 64, 178, 548, 20)
    text(menu, "SAVED LOAD ORDER", 668, 178, 548, 20)
    panel(menu, 64, 211, 548, 337, {0.07, 0.09, 0.11})
    panel(menu, 668, 211, 548, 337, {0.07, 0.09, 0.11})
    local empty = text(menu, "No presets yet. Save your draft to create one.", 78, 236, 520, 19)
    local status = text(menu, result.message or "", 64, 560, 1152, 19)
    local detail = text(menu, "", 64, 586, 1152, 16, {0.7, 0.75, 0.8})
    local confirm = confirmations(status)
    local function current()
        local index = S.position(items, selected)
        return index and items[index]
    end
    local function describe()
        local item = current()
        if not item then
            detail:setText("Current draft: " .. context.count .. " mods. Presets save order, settings profile and component rankings, not mod options or maps.")
            return
        end
        local ranked = {}
        for _, group in ipairs(state and state.groups or {}) do
            if S.decodeRanking(item.ranking)[group.key] then table.insert(ranked, group.label) end
        end
        detail:setText("Component rankings: " .. (#ranked > 0 and table.concat(ranked, ", ") or "load order for all"))
    end
    -- ListSetup frees its named model tree on close. Keep that tree separate
    -- from the popup's BO3StackPresets.buttonPrompts model to avoid double-free.
    DataSources.BO3StackSavedPresets = DataSourceHelpers.ListSetup("BO3StackSavedPresets", function()
        local rows = {}
        for _, item in ipairs(items) do
            table.insert(rows, {models = {id = item.id, pane = "left", marked = 0,
                name = S.short(item.name, 36) .. "  /  " .. #item.mods .. " mods"}})
        end
        return rows
    end, true)
    DataSources.BO3StackPresetOrder = DataSourceHelpers.ListSetup("BO3StackPresetOrder", function()
        local rows = {}
        local item = current()
        if item then
            local settingsMod = S.settingsMod(item.mods, item.settings)
            for index, mod in ipairs(item.mods) do
                local installed = state and S.position(state.available, mod.id)
                local tag = settingsMod and settingsMod.id == mod.id and "  (settings)" or ""
                table.insert(rows, {models = {id = mod.id, pane = "right", marked = 0,
                    name = index .. ".  " .. (installed and "" or "[MISSING] ") .. S.short(mod.title, 40 - #tag) .. tag}})
            end
        end
        return rows
    end, true)
    local presetList = list(menu, controller, "BO3StackSavedPresets", 64, 215, 9)
    local preview = list(menu, controller, "BO3StackPresetOrder", 668, 215, 9)
    menu.primaryList, menu.orderList = presetList, preview
    local focus = panes(controller, presetList, preview)
    focus.id = selected
    local function update(message)
        focus.id = focus.pane == "left" and selected or focus.id
        focus.refresh()
        empty:setAlpha(#items == 0 and 1 or 0)
        status:setText(message or (#items > 0 and "Load restores the complete saved order. Apply in the editor." or ""))
        describe()
    end
    focus.watch(function(pane, id)
        if pane == "left" and id ~= selected then
            selected = id
            confirm.cancel()
            focus.updating = true
            preview:updateDataSource()
            focus.updating = false
            describe()
        end
    end)
    menu.bo3StackSelectRow = function(element)
        if CoD.SafeGetModelValue(element:getModel(), "pane") == "left" then
            selected = CoD.SafeGetModelValue(element:getModel(), "id")
            confirm.cancel()
            focus.focus("left", selected)
            update()
        end
    end
    local function changed(response)
        if response.ok then
            items = response.items
            selected = response.selected ~= "" and response.selected or (items[1] and items[1].id)
            confirm.cancel()
            focus.pane = "left"
            update(response.message)
        else status:setText(response.message) end
        return response
    end
    local function nameEntry(title, initial, submit)
        confirm.cancel()
        S.presetNameContext = {title = title, name = initial, save = submit}
        OpenPopup(menu, "BO3StackPresetName", controller)
    end
    local function save()
        if context.count == 0 then status:setText("Your draft is empty. Add mods in the editor first."); return end
        local number = 1
        local function exists(name)
            for _, item in ipairs(items) do if item.name == name then return true end end
        end
        while exists("Preset " .. number) do number = number + 1 end
        nameEntry("NAME YOUR PRESET", "Preset " .. number, function(name)
            return changed(S.presetRequest("save/" .. S.hex(name) .. "/" .. context.selection))
        end)
    end
    local function rename()
        local item = current()
        if not item then status:setText("Select a preset first."); return end
        nameEntry("RENAME PRESET", item.name, function(name)
            return changed(S.presetRequest("rename/" .. item.id .. "/" .. S.hex(name)))
        end)
    end
    local function load()
        confirm.cancel()
        local item = current()
        if not item then status:setText("Save or select a preset first."); return end
        Engine.Mods_Lists_UpdateMods()
        state = S.snapshot()
        if not state then status:setText("Could not refresh installed mods. Try again."); return end
        local restored, missing = S.restorePreset(item, state.available)
        if not restored then
            preview:updateDataSource()
            status:setText("Cannot load: " .. #missing .. " missing mod(s), first " .. S.short(missing[1].title, 40) ..
                ". Subscribe again on Steam, then retry.")
            return
        end
        context.restore(restored, item.name, item.settings, item.ranking)
        GoBack(menu, controller)
    end
    local function replace()
        local item = current()
        if not item then status:setText("Select a preset first."); return end
        if context.count == 0 then status:setText("Your draft is empty. Add mods in the editor first."); return end
        if not confirm.ask("replace/" .. item.id, "Replace " .. item.name .. " with the current draft? Press Replace again to confirm.") then return end
        changed(S.presetRequest("replace/" .. item.id .. "/" .. context.selection))
    end
    local function delete()
        local item = current()
        if not item then status:setText("Select a preset first."); return end
        if not confirm.ask("delete/" .. item.id, "Delete " .. item.name .. "? Press Delete again to confirm.") then return end
        changed(S.presetRequest("delete/" .. item.id))
    end
    inputButton(menu, "LOAD", "Enter", "primary_button_image", 64, 616, 170, load)
    button(menu, "SAVE NEW", 248, 616, 140, save)
    button(menu, "REPLACE", 402, 616, 130, replace)
    button(menu, "RENAME", 546, 616, 130, rename)
    button(menu, "DELETE", 690, 616, 130, delete)
    button(menu, "BACK", 834, 616, 130, function() GoBack(menu, controller) end)
    inputHints(menu, {
        {"primary_button_image", "load to draft", 170, "Enter"},
        {"alt2_button_image", "save new", 130, "N"},
        {"alt1_button_image", "replace", 120, "R"},
        {"left_stick_button_image", "rename", 120, "M"},
        {"right_stick_button_image", "delete", 120, "D"},
        {"secondary_button_image", "back", 100, "Esc"}},
        64, 672, 1152, 16, {0.65, 0.7, 0.75})
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBA_PSCROSS, "ENTER", load, "Load to draft")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBY_PSTRIANGLE, "N", save, "Save new")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBX_PSSQUARE, "R", replace, "Replace")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_LSTICK_PRESSED, "M", rename, "Rename")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_RSTICK_PRESSED, "D", delete, "Delete")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBB_PSCIRCLE, nil, function() GoBack(menu, controller) end, "Back")
    update(result.ok and nil or result.message)
    return finish(menu, controller)
end

function S.viewer(controller)
    if not S.frontend() then return end
    local state = assert(S.snapshot(), "Workshop Stack is unavailable")
    local menu = baseMenu("BO3StackLoadedMods", controller, "LOADED MODS  /  " .. #state.active,
        "Active load order. Mod 1 wins overlapping assets unless a component ranking says otherwise.")
    local settingsMod = S.settingsMod(state.active, state.settings)
    DataSources.BO3StackLoaded = DataSourceHelpers.ListSetup("BO3StackLoaded", function()
        local result = {}
        for index, item in ipairs(state.active) do
            local tag = settingsMod and settingsMod.id == item.id and "  (settings)" or ""
            table.insert(result, {models = {id = item.id, marked = 0, name = index .. ".  " .. S.short(item.title, 48 - #tag) .. tag}})
        end
        return result
    end, true)
    panel(menu, 64, 182, 1152, 417, {0.07, 0.09, 0.11})
    menu.primaryList = list(menu, controller, "BO3StackLoaded", 84, 194, (S.joinText or "") ~= "" and 9 or 11)
    if #state.active == 0 then text(menu, "No gameplay mods are loaded.", 84, 210, 1000, 20) end
    -- Co-op: why this player's stack differs from the lobby host's, one sentence per line.
    local rest, line = S.joinText or "", 0
    while rest ~= "" and line < 3 do
        local stop = string.find(rest, ". ", 1, true)
        text(menu, stop and string.sub(rest, 1, stop) or rest, 84, 534 + line * 22, 1112, 18, {1, 0.55, 0.15})
        rest = stop and string.sub(rest, stop + 2) or ""
        line = line + 1
    end
    local ranked = {}
    local ranking = S.decodeRanking(state.ranking)
    for _, group in ipairs(state.groups or {}) do
        local order = ranking[group.key]
        if order then
            local index = S.position(state.active, order[1])
            table.insert(ranked, group.label .. ": " .. S.short(index and state.active[index].title or order[1], 24))
        end
    end
    text(menu, #ranked > 0 and "Component rankings  /  " .. table.concat(ranked, "    ") or "Every component follows the load order.",
        64, 606, 1152, 16, {0.7, 0.75, 0.8})
    local back = function() GoBack(menu, controller) end
    inputButton(menu, "CLOSE", "Esc", "secondary_button_image", 64, 636, 200, back)
    inputHints(menu, {
        {"right_stick_button_image", "close", 120, "L"},
        {"dpad_ud_button_image", "browse", 130, "Up/Down"}},
        290, 646, 800, 16, {0.65, 0.7, 0.75})
    bind(menu, controller, Enum.LUIButton.LUI_KEY_XBB_PSCIRCLE, nil, back, "Close")
    bind(menu, controller, Enum.LUIButton.LUI_KEY_RSTICK_PRESSED, "L", back, "Close")
    return finish(menu, controller)
end

local function menuCopy(value)
    local result = {}
    for key, item in pairs(value or {}) do result[key] = item end
    return result
end

-- Re-raises a caught error unchanged. A mod may replace the global error()
-- with one that only prints (AAE); a caught failure must still unwind.
local function rethrow(reason)
    error(reason, 0)
    assert(false, reason)
    local unwind = nil
    unwind(reason)
end

function S.canonical(path)
    local name = string.lower(path)
    return (string.gsub(string.gsub(name, "%.lua$", ""), "[.\\]", "/"))
end

-- Handlers a provider's menu code registers run later, after the opening
-- action returned. Capture the provider at registration so its buttons,
-- model updates, conditions and close handlers keep seeing its private CoD.
function S.installMenuCallbackContexts()
    local context = S.menuCallbackContext
    if not context then
        context = {hooks = setmetatable({}, {__mode = "k"}), owners = setmetatable({}, {__mode = "k"})}
        S.menuCallbackContext = context
        local function pack(...) return {n = select("#", ...), ...} end
        context.bind = function(provider, action)
            if type(action) ~= "function" or context.owners[action] then return action end
            provider.callbacks = provider.callbacks or setmetatable({}, {__mode = "kv"})
            if provider.callbacks[action] then return provider.callbacks[action] end
            local wrapped = function(...)
                local previous, previousOwner = _G.CoD, context.active
                _G.CoD, context.active = provider.environment.CoD, provider
                local result = pack(pcall(action, ...))
                _G.CoD, context.active = previous, previousOwner
                if not result[1] then rethrow(result[2]) end
                return unpack(result, 2, result.n)
            end
            provider.callbacks[action] = wrapped
            context.owners[wrapped] = provider
            return wrapped
        end
        context.hook = function(owner, name, arguments, conditions)
            if not owner or type(owner[name]) ~= "function" then return end
            local slots = context.hooks[owner]
            if not slots then slots = {}; context.hooks[owner] = slots end
            if owner[name] == slots[name] then return end
            local original = owner[name]
            local wrapped = function(...)
                local provider = context.active
                if not provider then return original(...) end
                local args = pack(...)
                for _, index in ipairs(arguments) do args[index] = context.bind(provider, args[index]) end
                if conditions and type(args[conditions]) == "table" then
                    local entries = {}
                    for index, entry in ipairs(args[conditions]) do
                        entries[index] = menuCopy(entry)
                        entries[index].condition = context.bind(provider, entry.condition)
                    end
                    args[conditions] = entries
                end
                return original(unpack(args, 1, args.n))
            end
            slots[name], owner[name] = wrapped, wrapped
        end
    end
    local element = LUI and LUI.UIElement
    context.hook(element, "registerEventHandler", {3})
    context.hook(element, "linkToElementModel", {5})
    context.hook(element, "subscribeToModel", {3})
    context.hook(element, "mergeStateConditions", {}, 2)
    context.hook(CoD.Menu, "AddButtonCallbackFunction", {6, 7})
    context.hook(LUI, "OverrideFunction_CallOriginalFirst", {3})
    context.hook(LUI, "OverrideFunction_CallOriginalSecond", {3})
    return context.bind
end

local function menuRowKey(row)
    if row.bo3StackMenuKey then return row.bo3StackMenuKey end
    local param = row.param
    -- Stock navigation descriptors allocate separate tables per provider.
    -- Their destination identifies the action; a Lua table address does not.
    if type(param) == "table" and param.targetName then param = param.targetName end
    -- Keep distinct mod settings even when authors reused the same customId.
    return tostring(row.customId or "") .. "\031" .. tostring(row.optionDisplay or row.stringRef or "") ..
        "\031" .. tostring(param or "")
end

-- Append one provider's lobby rows that the winning catalog does not have.
-- Rows keep their own action, bound to the provider, and navigate to the
-- provider's private menu names.
function S.mergeMenuRows(primary, additions, known, provider, bindAction, aliases)
    local seen = {}
    for _, row in ipairs(primary) do seen[menuRowKey(row)] = true end
    for _, row in ipairs(additions) do
        local key = menuRowKey(row)
        if row.action and not seen[key] and not known[key] then
            local copy = menuCopy(row)
            copy.customId = "bo3stack_" .. provider .. "_" .. tostring(row.customId or #primary + 1)
            copy.action = bindAction(row.action)
            copy.bo3StackProvider = provider
            copy.bo3StackMenuKey = key
            if type(row.param) == "table" and row.param.targetName and aliases and aliases[row.param.targetName] then
                copy.param = menuCopy(row.param)
                copy.param.targetName = aliases[row.param.targetName]
            end
            table.insert(primary, copy)
            seen[key] = true
        end
    end
    return primary
end

-- A provider's private environment: its own CoD (falling back to the public
-- one), its own lobby catalog, and its own copies of modules another mod
-- displaced; other modules it requires cannot change the public catalog. Menus it registers keep their names unless another mod already
-- registered a different menu under that name; then they are published
-- under a private alias that only this provider's navigation uses.
function S.providerEnvironment(id, publicCoD)
    local env = setmetatable({}, {__index = _G})
    env._G = env
    env.CoD = setmetatable({}, {__index = publicCoD})
    env.CoD.LobbyBase = menuCopy(publicCoD.LobbyBase)
    env.CoD.LobbyMenus = {}
    -- Some mods extend a cached stock button module instead of defining a
    -- full catalog. Give them independent descriptors.
    env.CoD.LobbyButtons = menuCopy(publicCoD.LobbyButtons)
    for key, descriptor in pairs(env.CoD.LobbyButtons) do
        if type(descriptor) == "table" then env.CoD.LobbyButtons[key] = menuCopy(descriptor) end
    end
    local aliases = {}
    local publicMenus = LUI.createMenu
    local menus = setmetatable({}, {
        __index = function(_, name) return publicMenus[aliases[name] or name] end,
        __newindex = function(_, name, constructor)
            local existing = rawget(publicMenus, name)
            if existing == nil or existing == constructor then
                publicMenus[name] = constructor
            else
                local alias = "BO3Stack_" .. id .. "_" .. tostring(name)
                aliases[name] = alias
                publicMenus[alias] = constructor
            end
        end
    })
    env.LUI = setmetatable({createMenu = menus}, {__index = LUI})
    -- Storage calls from this provider's code use its own loadout save.
    local storageEngine = rawget(_G, "BO3StackStorageEngine")
    if type(storageEngine) == "function" then
        env.Engine = storageEngine(id)
        -- Metatable and raw access to the scoped Engine reach the real one.
        local globals = rawget(_G, "BO3StackStorageGlobals")
        if type(globals) == "table" then for name, value in pairs(globals) do env[name] = value end end
    end
    for _, name in ipairs({"OpenOverlay", "OpenPopup", "NavigateToMenu", "OpenSystemOverlay"}) do
        if type(_G[name]) == "function" then
            env[name] = function(menu, target, ...) return _G[name](menu, aliases[target] or target, ...) end
        end
    end
    local loaded = {}
    -- Other modules use the ordinary loader and run in the public
    -- environment. One can still assign a lobby table this environment keeps
    -- private (a wrapper's "_og" base catalog resets CoD.LobbyButtons, for
    -- example), which would drop the winning catalog's buttons. Such changes
    -- belong to this provider: move them here and restore the public tables.
    -- The loader runs a module once per VM, so its recorded changes are given
    -- (as copies) to every other provider that requires it.
    local privateTables = {"LobbyBase", "LobbyMenus", "LobbyButtons"}
    S.publicModuleEffects = S.publicModuleEffects or {}
    local function catalogCopy(value)
        if type(value) ~= "table" then return value end
        local copy = menuCopy(value)
        for k, v in pairs(copy) do if type(v) == "table" then copy[k] = menuCopy(v) end end
        return copy
    end
    local function pack(...) return {n = select("#", ...), ...} end
    local function public(path)
        local name = S.canonical(path)
        local before = {}
        for _, key in ipairs(privateTables) do
            local value, entries = rawget(publicCoD, key), {}
            if type(value) == "table" then for k, v in pairs(value) do entries[k] = v end end
            before[key] = {value = value, entries = entries}
        end
        local result = pack(pcall(require, path))
        local effects = {}
        for _, key in ipairs(privateTables) do
            local old, now = before[key], rawget(publicCoD, key)
            if now ~= old.value then
                table.insert(effects, {key = key, value = catalogCopy(now)})
                rawset(env.CoD, key, now)
                rawset(publicCoD, key, old.value)
            elseif type(now) == "table" then
                local changed = {}
                for k, v in pairs(now) do if old.entries[k] ~= v then changed[k] = true end end
                for k in pairs(old.entries) do if now[k] == nil then changed[k] = true end end
                if next(changed) then
                    local private, entries = rawget(env.CoD, key), {}
                    for k in pairs(changed) do
                        entries[k] = {value = catalogCopy(now[k])}
                        if type(private) == "table" then private[k] = now[k] end
                        now[k] = old.entries[k]
                    end
                    table.insert(effects, {key = key, entries = entries})
                end
            end
        end
        if #effects > 0 then
            S.publicModuleEffects[name] = effects
            local keys = {}
            for _, effect in ipairs(effects) do table.insert(keys, effect.key) end
            require("bo3stack/note/Menu provider=" .. id .. " module=" .. name ..
                " kept private: " .. table.concat(keys, ","))
        elseif S.publicModuleEffects[name] then
            -- Already loaded for another provider: apply the same changes here.
            for _, effect in ipairs(S.publicModuleEffects[name]) do
                if effect.entries then
                    local private = rawget(env.CoD, effect.key)
                    if type(private) == "table" then
                        for k, entry in pairs(effect.entries) do private[k] = catalogCopy(entry.value) end
                    end
                else
                    rawset(env.CoD, effect.key, catalogCopy(effect.value))
                end
            end
        end
        if not result[1] then rethrow(result[2]) end
        return unpack(result, 2, result.n)
    end
    env.require = function(path)
        local name = S.canonical(path)
        if loaded[name] then return true end
        local catalog = name == "ui/t6/lobby/lobbymenus" or name == "ui/t6/lobby/lobbymenubuttons"
        if catalog or require("bo3stack/menu-displaced/" .. id .. "/" .. name) then
            loaded[name] = true
            if require("bo3stack/menu-source/" .. id .. "/" .. name) then return true end
            loaded[name] = nil
            if not catalog then rethrow("Could not initialize " .. name .. " for mod " .. id) end
        end
        return public(path)
    end
    return env, aliases
end

-- Adds the buttons a provider's private catalog has and the public one lacks.
function S.fillMenuButtons(publicCoD, private, id)
    local public = rawget(publicCoD, "LobbyButtons")
    if type(public) ~= "table" or type(private) ~= "table" then return false end
    local added = 0
    for key, descriptor in pairs(private) do
        if rawget(public, key) == nil then
            public[key] = descriptor
            added = added + 1
        end
    end
    if added > 0 then require("bo3stack/note/Menu provider=" .. id .. " buttons added to the winning catalog: " .. added) end
    return added > 0
end

function S.installMenuContributions()
    -- Rows counted for an earlier stack never trim this one's lists.
    S.menuRowsAdded = nil
    if not S.frontend() or not CoD.LobbyMenus or not CoD.LobbyButtons or
        type(CoD.LobbyMenus.AddButtonsForTarget) ~= "function" then return end
    if CoD.LobbyMenus.AddButtonsForTarget == S.menuComposition then return end
    local state = S.snapshot()
    if not state or #state.active < 2 or not require("bo3stack/menu-providers") then return end
    local publicCoD = CoD
    local original = CoD.LobbyMenus.AddButtonsForTarget
    local providers, filled = {}, false
    rawset(_G, "BO3StackMenuEnvironments", {})
    local function diagnostic(id, message)
        require("bo3stack/diagnostic/Menu contribution " .. id .. ": " .. tostring(message))
    end
    for _, item in ipairs(BO3StackMenuProviders or {}) do
        if not item.active then
            local env, aliases = S.providerEnvironment(item.id, publicCoD)
            BO3StackMenuEnvironments[item.id] = env
            local ok, reason = pcall(env.require, "ui.t6.lobby.lobbymenus")
            if ok and type(rawget(env.CoD.LobbyMenus, "AddButtonsForTarget")) == "function" then
                if item.menus then
                    -- The engine linked this provider's menu builder, but
                    -- another provider's button catalog won: the builder
                    -- reads buttons only its own catalog defines (AAE's
                    -- AAE_* buttons under Spiritual Invasion's catalog).
                    -- Add those, and keep the winning catalog's versions of
                    -- the buttons both define. Its rows already come from the
                    -- public builder, so it is not a contributor.
                    filled = S.fillMenuButtons(publicCoD, rawget(env.CoD, "LobbyButtons"), item.id) or filled
                else
                    table.insert(providers, {id = item.id, environment = env, aliases = aliases})
                end
            else
                diagnostic(item.id, reason or "no AddButtonsForTarget")
            end
        end
    end
    if #providers == 0 and not filled then return end
    local known = {}
    for _, descriptor in pairs(CoD.LobbyButtons) do
        if type(descriptor) == "table" and descriptor.customId then known[menuRowKey(descriptor)] = true end
    end
    local bind = S.installMenuCallbackContexts()
    S.menuComposition = function(controller, target)
        local rows = original(controller, target)
        if not S.frontend() or type(rows) ~= "table" then
            S.menuRowsAdded = nil
            return rows
        end
        local current = S.snapshot()
        local ordered, winner = {}, #rows
        for _, mod in ipairs(current and current.active or {}) do
            for _, provider in ipairs(providers) do
                if provider.id == mod.id then table.insert(ordered, provider) end
            end
        end
        for _, provider in ipairs(ordered) do
            local ok, extra = pcall(provider.environment.CoD.LobbyMenus.AddButtonsForTarget, controller, target)
            if ok and type(extra) == "table" then
                local before = #rows
                S.mergeMenuRows(rows, extra, known, provider.id, function(action) return bind(provider, action) end, provider.aliases)
                local note = tostring(target) .. "|" .. provider.id
                provider.noted = provider.noted or {}
                if not provider.noted[note] then
                    provider.noted[note] = true
                    require("bo3stack/note/Menu rows target=" .. tostring(target) .. " provider=" .. provider.id ..
                        " offered=" .. #extra .. " added=" .. (#rows - before) .. " winner=" .. before)
                end
            elseif not provider.reported then
                provider.reported = true
                diagnostic(provider.id, extra)
            end
        end
        S.menuRowsAdded = #rows - winner
        return rows
    end
    CoD.LobbyMenus.AddButtonsForTarget = S.menuComposition
end

function S.boundMenuList(container, list, owner)
    if not container or not list or list.bo3StackBounds or not list.isUIList or
        list.hCount ~= 1 or type(list.vCount) ~= "number" or list.vCount < 2 or list.vCount > 64 or
        type(container.getHeight) ~= "function" or type(container.getFirstChild) ~= "function" or
        type(list.updateLayout) ~= "function" or type(list.setVerticalCount) ~= "function" then return end
    local original = list.updateLayout
    local busy = false
    local natural = list.vCount
    -- Added rows can make a grid taller than its owning vertical container.
    -- Native layout then draws buttons outside the parent's mouse bounds.
    -- Keep the native grid, focus and scrolling; reduce only visible rows,
    -- and only as many as Stack added. A mod's own list keeps the rows it
    -- shows without Stack, even when it already overflows its container.
    local function fit()
        local floor = math.max(2, natural - math.max(0, tonumber(S.menuRowsAdded) or 0))
        local available = container:getHeight()
        if type(available) ~= "number" or available <= 0 then return end
        local child, seen = container:getFirstChild(), 0
        while child do
            seen = seen + 1
            if seen > 64 or type(child.getHeight) ~= "function" or
                type(child.getNextSibling) ~= "function" then return end
            if child ~= list then available = available - math.max(0, child:getHeight()) end
            child = child:getNextSibling()
        end
        if available <= 0 then return end
        while list.vCount > floor and type(list.height) == "number" and list.height > available do
            list:setVerticalCount(list.vCount - 1, true)
        end
        -- A first lobby can be measured while its container is still short.
        -- Give rows back, up to the native count, once they fit again.
        while list.vCount < natural do
            local count = list.vCount
            list:setVerticalCount(count + 1, true)
            if type(list.height) ~= "number" or list.height > available then
                list:setVerticalCount(count, true)
                break
            end
        end
    end
    list.bo3StackBounds = true
    local function pack(...) return {n = select("#", ...), ...} end
    list.updateLayout = function(self, ...)
        if busy then return original(self, ...) end
        busy = true
        local result
        local ok, reason = pcall(function(...)
            result = pack(original(self, ...))
            fit()
        end, ...)
        busy = false
        if not ok then rethrow(reason) end
        return unpack(result, 1, result.n)
    end
    busy = true
    local ok, reason = pcall(fit)
    busy = false
    if not ok then rethrow(reason) end
    -- A lobby rebuilt while returning from a match attaches before its
    -- container has a height, and the grid may not lay out again. Re-fit
    -- from the owning menu's timer; a fitting list is left unchanged.
    if owner and type(owner.addElement) == "function" and LUI.UITimer then
        owner:addElement(LUI.UITimer.newElementTimer(500, false, function()
            if busy then return end
            busy = true
            pcall(fit)
            busy = false
        end))
    end
end

-- The XUIDs of the other players in a lobby this player hosts, comma
-- separated; "?" when the lobby cannot list them.
function S.lobbyMembers(lobby)
    local members = {}
    local ok = pcall(function()
        local clients = Engine.LobbyGetSessionClients(Enum.LobbyModule.LOBBY_MODULE_HOST, lobby)
        for _, client in ipairs(clients.sessionClients) do
            if not client.isHost and not client.isLocal and client.xuid ~= nil then
                table.insert(members, tostring(client.xuid))
            end
        end
    end)
    return ok and table.concat(members, ",") or "?"
end

-- The remote host's XUID while another player hosts this player's lobby,
-- "self:<XUID>|<player XUID>,..." while this player hosts, "" without a
-- lobby, "?" when the lobby functions are unavailable. The host part
-- mirrors the native lobby-load lookup.
function S.lobbyHost()
    local host = ""
    local ok = pcall(function()
        for _, lobby in ipairs({Enum.LobbyType.LOBBY_TYPE_GAME, Enum.LobbyType.LOBBY_TYPE_PRIVATE}) do
            if Engine.IsLobbyActive(lobby) then
                host = tostring(Engine.GetLobbyHostXuid(lobby))
                if Engine.IsLobbyHost(lobby) then host = "self:" .. host .. "|" .. S.lobbyMembers(lobby) end
                return
            end
        end
    end)
    return ok and host or "?"
end

-- Co-op: while joined to a friend's lobby, keep this player's stack equal to
-- the host's shared stack and explain when it cannot match. While hosting,
-- warn about players who would be disconnected when the match starts.
function S.watchHost(menu)
    local shown = ""
    menu:addElement(LUI.UITimer.newElementTimer(3000, false, function()
        if not S.frontend() or S.disabled then return end
        rawset(_G, "BO3StackJoinStatus", nil)
        require("bo3stack/join-sync/" .. S.lobbyHost())
        local status = BO3StackJoinStatus
        local headline = type(status) == "table" and type(status.headline) == "string" and status.headline or ""
        S.joinText = type(status) == "table" and type(status.text) == "string" and status.text or ""
        -- The toast fits about 24 characters; the Loaded Mods viewer explains.
        if headline ~= "" and S.joinText ~= shown then
            local ok, reason = pcall(CoD.OverlayUtility.ShowToast, "DefaultState", "CO-OP  /  SEE LOADED MODS", headline)
            if not ok then require("bo3stack/diagnostic/Join toast: " .. tostring(reason)) end
        end
        shown = S.joinText
    end))
end

function S.attachLobby(menu, controller)
    if not S.frontend() or menu.bo3StackPrompt then return end
    pcall(S.watchHost, menu)
    local container = menu.LeftContainer and menu.LeftContainer.selectionList
    S.boundMenuList(container, container and container.selectionList, menu)
    local function show()
        if S.frontend() and not S.disabled and not menu.occludedBy then OpenPopup(menu, "BO3StackLoadedMods", controller) end
    end
    local prompt = button(menu, "", 824, 2, 392, show)
    menu.bo3StackPrompt = prompt
    S.prompts = S.prompts or {}
    if #S.prompts >= 32 then table.remove(S.prompts, 1) end
    table.insert(S.prompts, prompt)
    local count = 0
    local icon = controllerIcon(prompt, "right_stick_button_image", 356, 7, menu)
    local refreshInput = onInputSource(prompt.label, function(usingGamepad)
        prompt.label:setText((usingGamepad and "" or "PRESS [L]  ") .. "LOADED MODS (" .. count .. ")")
        icon:setAlpha(usingGamepad and 1 or 0)
    end)
    local function update()
        local state = S.snapshot()
        count = state and #state.active or 0
        refreshInput()
        prompt:setAlpha(S.frontend() and not S.disabled and 1 or 0)
    end
    bind(menu, controller, Enum.LUIButton.LUI_KEY_RSTICK_PRESSED, "L", show, "Loaded mods")
    menu:subscribeToModel(Engine.CreateModel(Engine.GetGlobalModel(), "ModsGlobal.update"), update)
    update()
end

local function checked(constructor)
    return function(controller)
        local ok, result = pcall(constructor, controller)
        if not ok then
            require("bo3stack/diagnostic/" .. tostring(result))
            rethrow(result)
        end
        return result
    end
end
-- Turned off: when no mod was active BO3 keeps these menus loaded, so give
-- them back BO3's own MODS and lobby menus and hide the Loaded Mods prompt.
function S.disable()
    S.disabled = true
    for name, original in pairs(S.stockMenus or {}) do LUI.createMenu[name] = original or nil end
    if S.lobbyWrapper and LUI.createMenu.Lobby == S.lobbyWrapper then LUI.createMenu.Lobby = S.lobbyOriginal end
    for _, prompt in ipairs(S.prompts or {}) do pcall(prompt.setAlpha, prompt, 0) end
end

registerRow()
do
    -- A provider whose menu code fails keeps the winning menus unchanged.
    local ok, reason = pcall(S.installMenuContributions)
    if not ok then require("bo3stack/diagnostic/Menu composition: " .. tostring(reason)) end
end
-- This file runs several times per menu VM; keep the first non-Stack
-- constructor of each menu (false: none) for S.disable.
S.ownMenus = S.ownMenus or {}
S.stockMenus = S.stockMenus or {}
local function install(name, constructor)
    local current = LUI.createMenu[name]
    if current == nil or not S.ownMenus[current] then S.stockMenus[name] = current or false end
    local menu = checked(constructor)
    S.ownMenus[menu] = true
    LUI.createMenu[name] = menu
end
install("BO3StackLoadedMods", S.viewer)
install("BO3StackPresets", S.presets)
install("BO3StackPresetName", S.presetName)
install("BO3StackComponents", S.components)
install("MenuModsLoad", S.editor)
if LUI.createMenu.Lobby and LUI.createMenu.Lobby ~= S.lobbyWrapper then
    local original = LUI.createMenu.Lobby
    S.lobbyOriginal = original
    S.lobbyWrapper = function(controller)
        local menu = original(controller)
        if not S.disabled then S.attachLobby(menu, controller) end
        return menu
    end
    LUI.createMenu.Lobby = S.lobbyWrapper
end
if type(collectgarbage) == "function" then pcall(collectgarbage, "collect") end
