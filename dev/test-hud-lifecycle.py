"""Verify HUD lifecycle resilience, stock widget child-field gap-filling,
StartMenu_Main / UIFrame tab fallback, and frontend preset key guards on Lua 5.1."""
import re
from pathlib import Path
from lupa.lua51 import LuaRuntime

root = Path(__file__).resolve().parents[1]
hud_header = (root / 'native/src/hud_lifecycle.hpp').read_text(encoding='utf-8')
hud_source = ''.join(re.findall(r'R"lua\((.*?)\)lua"', hud_header, re.S))
assert hud_source, 'Failed to extract hud_lifecycle::source'
frontend_source = (root / 'workshop/ui/bo3stack/frontend.lua').read_text(encoding='utf-8')


def make_vm():
    lua = LuaRuntime(unpack_returned_tuples=True)
    lua.execute(r'''
        currentMap = "zm_zod"
        reportedErrors = {}
        BO3StackReportError = function(msg) table.insert(reportedErrors, msg) end
        models = { global = { children = {} }, controllers = {} }
        Engine = {
            inputLocked = false,
            GetCurrentMap = function() return currentMap end,
            GetModelForController = function(c)
                if type(c) ~= "number" then
                    error("Engine.GetModelForController: expected integer, got " .. type(c))
                end
                models.controllers[c] = models.controllers[c] or { children = {} }
                return models.controllers[c]
            end,
            GetGlobalModel = function() return models.global end,
            CreateModel = function(parent, path)
                assert(type(parent) == "table", "nil parent model")
                parent.children[path] = parent.children[path] or { value = 0, children = {} }
                return parent.children[path]
            end,
            GetModel = function(parent, path)
                if not parent then return nil end
                parent.children[path] = parent.children[path] or { value = 0, children = {} }
                return parent.children[path]
            end,
            GetModelValue = function(m) return m and m.value or nil end,
            SetModelValue = function(m, v) if m then m.value = v end end,
            LockInput = function(_, locked) Engine.inputLocked = locked end,
        }
        Enum = {
            LUIButton = {
                LUI_KEY_XBB_PSCIRCLE = "CIRCLE",
                LUI_KEY_START = "START",
            }
        }
        local ElementMT = {}
        ElementMT.__index = ElementMT
        function ElementMT:addElement(child)
            assert(child ~= nil, "addElement(nil)")
            child._parent = self
            table.insert(self.children, child)
        end
        function ElementMT:getParent() return self._parent end
        function ElementMT:close()
            self._closed = true
            if self._parent then
                for i, c in ipairs(self._parent.children) do
                    if c == self then table.remove(self._parent.children, i); break end
                end
                self._parent = nil
            end
        end
        function ElementMT:setLeftRight(...) self._lr = {...} end
        function ElementMT:setTopBottom(...) self._tb = {...} end
        function ElementMT:setAlpha(a) self._alpha = a end
        function ElementMT:setImage(img) self._image = img end
        function ElementMT:setOwner(c) self._owner = c end
        function ElementMT:mergeStateConditions(conds)
            self._mergedConds = conds
            for _, c in ipairs(conds) do c.condition(self, self, {}) end
        end
        function ElementMT:subscribeToModel(m, fn)
            assert(m ~= nil, "subscribeToModel(nil)")
            fn(m)
        end
        function ElementMT:AddButtonCallbackFunction(_, _, key, shortcut, fn)
            self.buttons[shortcut or key] = fn
        end
        function newElem()
            return setmetatable({ children = {}, buttons = {} }, ElementMT)
        end
        LUI = {
            UIElement = setmetatable({ new = newElem }, { __index = ElementMT }),
            UIList = {
                new = newElem,
                setHorizontalCount = function() end,
                setDataSource = function() end,
            },
            UIFrame = {},
            createMenu = {},
        }
        LUI.UIFrame.changeFrameWidget = function(frame, widgetSpec)
            local cls = widgetSpec
            if type(cls) == "string" then
                local name = string.match(cls, "^CoD%.(.+)$")
                cls = name and CoD[name] or nil
            end
            if type(cls) ~= "table" or type(cls.new) ~= "function" then
                error("UIFrame:changeFrameWidget missing class " .. tostring(widgetSpec))
            end
            if frame.framedWidget then frame.framedWidget:close() end
            frame.framedWidget = cls.new(frame.menu or frame, frame.controller or 0)
            frame:addElement(frame.framedWidget)
        end
        LUI.UIFrame.new = function(menu, controller)
            local f = newElem()
            f.menu = menu
            f.controller = controller
            f.changeFrameWidget = LUI.UIFrame.changeFrameWidget
            return f
        end
        CoD = {
            DemoUtility = {},
            Menu = {
                NewForUIEditor = function(name)
                    local m = newElem()
                    m.id = "Menu." .. tostring(name)
                    LUI.lastCreatedMenu = m
                    return m
                end
            }
        }
        function StartMenuGoBack(m) m._wentBack = true end
    ''')
    return lua


# 1. AddHUDWidgets chaining, once-per-HUD dispatch, late CSC modules, and nil controller guard.
lua = make_vm()
lua.execute(r'''
    calls = {}
    CoD.DemoUtility.AddHUDWidgets = function(hud, event)
        table.insert(calls, "ext1:" .. tostring(event.controller))
    end
    LUI.createMenu.T7Hud_ZM = function(controller)
        local h = newElem()
        h.id = "T7Hud_ZM"
        h.Ammo = { ZmAmmo = { ZmAmmoBBGumMeterWidget = newElem() } }
        return h
    end
    function HUD_FirstSnapshot_Zombie(hud, event)
        -- Simulate AAE 4.2.0 hud.lua:2937 typo `event.controllerr` (nil) -> Engine.GetModelForController(nil).
        local m = Engine.CreateModel(Engine.GetModelForController(event.controllerr), "hudItems.bgb_mstimer")
        Engine.SetModelValue(m, 42)
        hud.T7HudMenuGameMode = LUI.createMenu.T7Hud_ZM(event.controller)
        hud:addElement(hud.T7HudMenuGameMode)
        return "snapshot_ok"
    end
    function HUD_FirstSnapshot(hud, event)
        local r = HUD_FirstSnapshot_Zombie(hud, event)
        hud.firstSnapshotProcessed = true
        return r
    end
''')
lua.execute(hud_source)
lua.execute(r'''
    -- Outside HUD_FirstSnapshot_Zombie, nil controller still errors as native BO3 expects.
    local okBefore = pcall(Engine.GetModelForController, nil)
    assert(not okBefore, "Engine.GetModelForController(nil) was left globally permissive before snapshot")

    liveHud = newElem()
    local res = HUD_FirstSnapshot(liveHud, { controller = 2 })
    assert(res == "snapshot_ok" and liveHud.firstSnapshotProcessed == true, "Snapshot did not complete cleanly")
    assert(#calls == 1 and calls[1] == "ext1:2", "AddHUDWidgets extension did not run once")
    assert(Engine.GetModelValue(Engine.GetModel(Engine.GetModelForController(2), "hudItems.bgb_mstimer")) == 42,
        "Defaulted controller model was not written to event.controller")

    local okAfter = pcall(Engine.GetModelForController, nil)
    assert(not okAfter, "Engine.GetModelForController was not restored after snapshot")

    -- Late CSC module installing a second AddHUDWidgets wrapper after first snapshot:
    local prevAdd = CoD.DemoUtility.AddHUDWidgets
    CoD.DemoUtility.AddHUDWidgets = function(h, ev)
        prevAdd(h, ev)
        table.insert(calls, "ext2:" .. tostring(ev.controller))
    end
''')
lua.execute(hud_source)
lua.execute(r'''
    assert(#calls == 2 and calls[2] == "ext2:2", "Late CSC AddHUDWidgets extension did not run on live HUD")
    liveHud:close()
    assert(BO3StackHudLifecycle.huds[liveHud] == nil, "Closed HUD remained in lifecycle table")
''')

# 2. Fault isolation in HUD_FirstSnapshot_Zombie: unparented T7HudMenuGameMode AND missing T7HudMenuGameMode.
lua = make_vm()
lua.execute(r'''
    currentMap = "zm_factory"
    LUI.createMenu.T7Hud_zm_factory = function(controller)
        local h = newElem()
        h.id = "T7Hud_zm_factory:" .. tostring(controller)
        h.Ammo = { ZmAmmo = {} }
        return h
    end
    throwBeforeConstruct = false
    function HUD_FirstSnapshot_Zombie(hud, event)
        if throwBeforeConstruct then
            error("early crash before T7HudMenuGameMode construction")
        end
        hud.HudSize_Container = newElem()
        hud.T7HudMenuGameMode = LUI.createMenu.T7Hud_zm_factory(event.controller)
        error("mid-snapshot crash before parenting")
    end
    function HUD_FirstSnapshot(hud, event)
        HUD_FirstSnapshot_Zombie(hud, event)
        hud.firstSnapshotProcessed = true
    end
''')
lua.execute(hud_source)
lua.execute(r'''
    -- 2a: Constructed but unparented before error -> parented to HudSize_Container -> hud, firstSnapshotProcessed = true.
    local hud1 = newElem()
    HUD_FirstSnapshot(hud1, { controller = 0 })
    assert(hud1.firstSnapshotProcessed == true, "firstSnapshotProcessed left nil after mid-snapshot error (pause deadlock!)")
    assert(hud1.HudSize_Container:getParent() == hud1, "HudSize_Container not attached to hud")
    assert(hud1.T7HudMenuGameMode:getParent() == hud1.HudSize_Container, "T7HudMenuGameMode not attached to HudSize_Container")
    assert(#BO3StackHudLifecycleErrors == 1 and #reportedErrors == 1, "Snapshot error diagnostic was not recorded")
    assert(not pcall(Engine.GetModelForController, nil), "Engine.GetModelForController not restored after throwing snapshot")

    -- 2b: Threw before constructing T7HudMenuGameMode -> fallback constructs map HUD and attaches it.
    throwBeforeConstruct = true
    local hud2 = newElem()
    HUD_FirstSnapshot(hud2, { controller = 1 })
    assert(hud2.firstSnapshotProcessed == true, "firstSnapshotProcessed left nil after early snapshot error")
    assert(hud2.T7HudMenuGameMode ~= nil and hud2.T7HudMenuGameMode.id == "T7Hud_zm_factory:1",
        "Fallback map HUD was not constructed")
    assert(hud2.T7HudMenuGameMode:getParent() == hud2, "Fallback map HUD was not attached to hud")
''')

# 3. Stock widget & HUD child-field gap-filling (RJoystickbtn, InventoryWidgetGenesis.BubbleGumPackInGame, real widgets untouched).
lua = make_vm()
lua.execute(r'''
    currentMap = "zm_genesis"
    BO3StackStockWidgetFields = {
        ["CoD.fe_RightContainerWithoutRightBoxes"] = { "Padbtn", "RJoystickbtn" },
        ["LUI.createMenu.T7Hud_zm_genesis"] = { "InventoryWidgetGenesis", "TrialWidgetGenesis0", "fullscreenContainer" },
        ["LUI.createMenu.T7Hud_zm_factory"] = { "Ammo", "fullscreenContainer" },
    }
    -- Replacement footer omits RJoystickbtn (e.g. Dutchman's footer).
    CoD.fe_RightContainerWithoutRightBoxes = {
        new = function()
            local e = newElem()
            e.Padbtn = newElem()
            return e
        end
    }
    -- Replacement HUD omits InventoryWidgetGenesis and fullscreenContainer, but provides real Ammo without BBGumMeter.
    LUI.createMenu.T7Hud_zm_factory = function()
        local h = newElem()
        h.id = "CustomFactoryHud"
        h.Ammo = newElem()
        h.Ammo.ZmAmmo = newElem()
        return h
    end
''')
lua.execute(hud_source)
lua.execute(r'''
    local footer = CoD.fe_RightContainerWithoutRightBoxes.new()
    assert(footer.RJoystickbtn ~= nil and footer.RJoystickbtn._alpha == 0, "Missing RJoystickbtn was not gap-filled invisibly")
    -- Not added to UIHorizontalList layout children!
    assert(#footer.children == 0, "Gap-filled stub polluted parent layout children list")
    footer.RJoystickbtn:mergeStateConditions({
        { stateName = "EnabledPC", condition = function() return true end }
    })

    -- Constructing T7Hud_zm_factory on zm_genesis gap-fills both T7Hud_zm_factory and T7Hud_zm_genesis stock fields.
    local hud = LUI.createMenu.T7Hud_zm_factory(0)
    assert(hud.fullscreenContainer ~= nil and hud.InventoryWidgetGenesis ~= nil,
        "Missing map-guaranteed stock HUD fields were not gap-filled")
    hud.InventoryWidgetGenesis.BubbleGumPackInGame:setLeftRight(false, false, -276, 92)
    hud.InventoryWidgetGenesis.GameTimeGroup:setLeftRight(true, false, 214, 610)
    hud.fullscreenContainer:addElement(newElem())

    -- Scalar properties on inert stubs stay nil!
    assert(hud.InventoryWidgetGenesis.spacing == nil and hud.InventoryWidgetGenesis.AAEPerkSlotWidget == nil,
        "Scalar/excluded properties auto-vivified on inert stub")

    -- Real widgets keep 100% normal nil behavior for optional subwidgets!
    assert(hud.Ammo.ZmAmmo.ZmAmmoBBGumMeterWidget == nil,
        "Real widget optional field ZmAmmoBBGumMeterWidget was wrongly stubbed!")
''')

# 4. StartMenu_Main late reassignment, UIFrame.changeFrameWidget missing/throwing tab fallback, and mid-constructor crash recovery.
lua = make_vm()
lua.execute(r'''
    -- Initial working stock StartMenu_Main:
    CoD.StartMenu_GameOptions_ZM = {
        new = function()
            local w = newElem()
            w.id = "StockGameOptionsZM"
            return w
        end
    }
    LUI.createMenu.StartMenu_Main = function(controller)
        local m = CoD.Menu.NewForUIEditor("StartMenu_Main")
        m.id = "WorkingFallbackStartMenu"
        m:AddButtonCallbackFunction(m, controller, Enum.LUIButton.LUI_KEY_XBB_PSCIRCLE, "ESCAPE", StartMenuGoBack)
        return m
    end
    function HUD_FirstSnapshot_Zombie(hud, event)
        -- Late reassignment inside HUD_FirstSnapshot_Zombie (like AAE 4.2.0):
        LUI.createMenu.StartMenu_Main = function(controller)
            local self = CoD.Menu.NewForUIEditor("StartMenu_Main")
            self.BlackBG = newElem()
            self.BlackBG:setImage("uie_fe_cp_background")
            self.BlackBG:setAlpha(0.9)
            self:addElement(self.BlackBG)
            self.TabFrame = LUI.UIFrame.new(self, controller)
            self:addElement(self.TabFrame)
            -- Request missing tab widget CoD.StartMenu_GameOptions_ZMAAE:
            self.TabFrame:changeFrameWidget("CoD.StartMenu_GameOptions_ZMAAE")
            if crashAfterTabFrame then
                self.timerlock = newElem()
                createdTimerLock = self.timerlock
                Engine.LockInput(controller, true)
                error("unexpected crash after BlackBG and LockInput")
            end
            self:AddButtonCallbackFunction(self, controller, Enum.LUIButton.LUI_KEY_XBB_PSCIRCLE, "ESCAPE", StartMenuGoBack)
            return self
        end
    end
''')
lua.execute(hud_source)
lua.execute(r'''
    local hud = newElem()
    HUD_FirstSnapshot_Zombie(hud, { controller = 0 })

    -- 4a: Missing CoD.StartMenu_GameOptions_ZMAAE falls back cleanly to CoD.StartMenu_GameOptions_ZM!
    local pauseMenu = LUI.createMenu.StartMenu_Main(0)
    assert(pauseMenu ~= nil and pauseMenu.buttons["ESCAPE"] ~= nil, "Pause menu lost ESC close handler")
    assert(pauseMenu.TabFrame.framedWidget ~= nil and pauseMenu.TabFrame.framedWidget.id == "StockGameOptionsZM",
        "UIFrame:changeFrameWidget did not fall back to CoD.StartMenu_GameOptions_ZM")

    -- 4b: Even if CoD.StartMenu_GameOptions_ZM is absent, changeFrameWidget falls back to an empty inert tab!
    local savedOpts = CoD.StartMenu_GameOptions_ZM
    CoD.StartMenu_GameOptions_ZM = nil
    local pauseMenu2 = LUI.createMenu.StartMenu_Main(0)
    assert(pauseMenu2 ~= nil and pauseMenu2.buttons["ESCAPE"] ~= nil, "Pause menu failed when no GameOptions class existed")
    assert(pauseMenu2.TabFrame.framedWidget ~= nil and pauseMenu2.TabFrame.framedWidget.id == "BO3StackFallbackTab",
        "UIFrame:changeFrameWidget did not fall back to inert tab element")
    CoD.StartMenu_GameOptions_ZM = savedOpts

    -- 4c: Mid-constructor crash after BlackBG + LockInput cleans up partial menu, unlocks input, and returns fallback StartMenu!
    crashAfterTabFrame = true
    local brokenPartial = nil
    local origNewMenu = CoD.Menu.NewForUIEditor
    CoD.Menu.NewForUIEditor = function(name)
        local m = origNewMenu(name)
        if not brokenPartial then brokenPartial = m end
        return m
    end
    local recoveredMenu = LUI.createMenu.StartMenu_Main(0)
    CoD.Menu.NewForUIEditor = origNewMenu
    assert(Engine.inputLocked == false, "Input remained locked after partial StartMenu_Main failure")
    assert(brokenPartial._closed == true and brokenPartial.BlackBG._alpha == 0 and
        createdTimerLock._closed == true and brokenPartial.timerlock == nil,
        "Partial blue-screen StartMenu_Main was not cleaned up")
    assert(recoveredMenu ~= nil and recoveredMenu.id == "WorkingFallbackStartMenu" and recoveredMenu.buttons["ESCAPE"] ~= nil,
        "Did not recover to fallback StartMenu_Main")
''')

# 4d: Emergency StartMenu_Main when initial StartMenu_Main itself throws with no prior fallback.
lua = make_vm()
lua.execute(r'''
    LUI.createMenu.StartMenu_Main = function(controller)
        local self = CoD.Menu.NewForUIEditor("StartMenu_Main")
        self.BlackBG = newElem()
        self.BlackBG:setAlpha(1)
        Engine.LockInput(controller, true)
        error("initial StartMenu_Main crashed")
    end
''')
lua.execute(hud_source)
lua.execute(r'''
    local emergency = LUI.createMenu.StartMenu_Main(0)
    assert(Engine.inputLocked == false, "Input stayed locked after emergency StartMenu_Main fallback")
    assert(emergency ~= nil and emergency.buttons["ESCAPE"] ~= nil and emergency.buttons["M"] ~= nil,
        "Emergency StartMenu_Main lacks ESC/Start close callbacks")
    emergency.buttons["ESCAPE"](emergency, emergency, 0)
    assert(emergency._wentBack == true, "Emergency StartMenu_Main ESC callback did not invoke StartMenuGoBack")
''')

# 5. Workshop Report #2: frontend.lua presetName skips AddKeyPressStateModel("_") and guards nil keyModel.
ui = LuaRuntime()
ui.execute(r'''
    addedKeys = {}
    Engine = {
        GetCurrentMap = function() return "core_frontend" end,
        Mods_Lists_UpdateMods = function() end,
        GetGlobalModel = function() return {} end,
        GetModelForController = function() return {} end,
        CreateModel = function(_, path) return { path = path } end,
        GetModel = function(_, path)
            -- Simulate BO3 returning nil for unsupported KeyPressBits._ and KeyPressBits.PERIOD:
            if path == "KeyPressBits._" or path == "KeyPressBits.PERIOD" then return nil end
            return { path = path, value = 0 }
        end,
        GetModelValue = function(m) return m.value end,
        SetModelValue = function(m, v) m.value = v end,
        UnsubscribeAndFreeModel = function() end,
        LastInput_Gamepad = function() return false end,
    }
    function require(req)
        if req == "bo3stack/state" then
            BO3StackNativeState = { active = {}, available = {}, settings = "", ranking = "v2", groups = {}, version = "1.2.8" }
            return true
        end
        return true
    end
    Enum = { LUIAlignment = { LUI_ALIGNMENT_LEFT = 0 }, LUIButton = {}, LUIButtonFlags = { FLAG_DOWN = 1 } }
    setmetatable(Enum.LUIButton, { __index = function(_, k) return k end })
    DataSources = { Controller = { getModel = function() return nil end } }
    DataSourceHelpers = { ListSetup = function(_, fn) return fn end }
    local methods = {}
    for _, n in ipairs({
        "setLeftRight","setTopBottom","setTTF","setAlignment","setHandleMouse","makeFocusable",
        "setOwner","setClass","setUseStencil","setHorizontalCount","setVerticalCount","close",
        "setRGB","setText","setImage","setMaterial","setShaderVector","setAlpha","setWidgetType",
        "linkToElementModel","setDataSource","registerEventHandler","addElement",
        "AddButtonCallbackFunction","processEvent"
    }) do methods[n] = function() end end
    function methods:subscribeToModel(model, fn, immediate)
        assert(model ~= nil, "subscribeToModel called with nil keyModel!")
        self.subs[model.path] = fn
        if immediate ~= false then fn(model) end
    end
    local function elem() return setmetatable({ subs = {} }, { __index = methods }) end
    LUI = {
        createMenu = { MenuModsLoad = elem, Lobby = elem },
        UIElement = { new = elem }, UIImage = { new = elem, GetCachedMaterial = function(x) return x end },
        UIText = { new = elem }, UIList = { new = elem },
        OverrideFunction_CallOriginalSecond = function() end,
    }
    CoD = {
        useController = true,
        Menu = {
            NewForUIEditor = elem,
            SetButtonLabel = function() end,
            AddKeyPressStateModel = function(_, key)
                assert(key ~= "_", "AddKeyPressStateModel called with unsupported '_' key!")
                addedKeys[key] = true
            end,
        },
        BitUtility = { IsBitwiseAndNonZero = function(v, f) return v == f end },
        SafeGetModelValue = function(m, k) return m and m[k] end,
    }
    function InheritFrom() return {} end
    function RegisterImage(x) return x end
    function GoBack() end
    function OpenPopup() end
''')
ui.execute(frontend_source)
ui.execute(r'''
    local S = BO3StackUI
    S.presetNameContext = { title = "SAVE PRESET", name = "Test", save = function() return { ok = true } end }
    local menu = S.presetName(0)
    assert(menu ~= nil, "S.presetName did not build menu")
    assert(not addedKeys["_"], "AddKeyPressStateModel was called for '_'")
    assert(addedKeys["A"] and addedKeys["SPACE"] and addedKeys["MINUS"] and addedKeys["PERIOD"],
        "Valid keyboard keys were not registered")
    assert(menu.subs["KeyPressBits.PERIOD"] == nil and menu.subs["KeyPressBits.A"] ~= nil,
        "Nil keyModel was not safely skipped")
    local rows = DataSources.BO3StackLetters()
    local hasUnderscoreInGrid = false
    for _, r in ipairs(rows) do
        if r.models.id == "_" then hasUnderscoreInGrid = true end
    end
    assert(hasUnderscoreInGrid, "'_' was removed from the clickable/controller letter grid")
''')

# 6. LUI memory budget regression: 900 untouched stock widgets stay unwrapped, lifecycle initializes once,
#    and 10 displaced widgets with 1,800 total instantiations add well under 120 KiB (was +11,663 KiB in 1.2.8).
mem_vm = make_vm()
refresh_match = re.search(r'refresh_source\s*=\s*"([^"]+)"', hud_header)
assert refresh_match, 'Failed to extract hud_lifecycle::refresh_source'
refresh_source = refresh_match.group(1)
mem_vm.execute('''
    origStockCtors = {}
    for i = 1, 900 do
        local fn = function() return newElem() end
        origStockCtors[i] = fn
        CoD["StockWidget" .. i] = { new = fn }
    end
    for i = 1, 10 do
        CoD["DisplacedWidget" .. i] = { new = function() return newElem() end }
    end
    collectgarbage("collect")
''')
mem_before = mem_vm.eval('collectgarbage("count")')
mem_vm.execute(hud_source)
mem_vm.execute('origSyncFn = BO3StackHudLifecycle.syncStockFields')
for i in range(1, 11):
    mem_vm.execute(
        'local reg=rawget(_G,"BO3StackStockWidgetFields") '
        'if type(reg)~="table" then reg={} rawset(_G,"BO3StackStockWidgetFields",reg) end '
        f'reg["CoD.DisplacedWidget{i}"]={{"ChildA","ChildB","ChildC"}} '
        'BO3StackHudLifecycle.syncStockFields()'
    )
for _ in range(8):
    mem_vm.execute(refresh_source)
mem_vm.execute(hud_source)
assert mem_vm.eval('BO3StackHudLifecycle.syncStockFields == origSyncFn'), \
    'Re-executing hud_lifecycle::source replaced lifecycle closures instead of reusing single VM instance'
mem_vm.execute('''
    for i = 1, 900 do
        assert(CoD["StockWidget" .. i].new == origStockCtors[i], "Untouched stock widget constructor was wrapped")
        CoD["StockWidget" .. i].new()
        CoD["StockWidget" .. i].new()
    end
    for i = 1, 10 do
        local inst = CoD["DisplacedWidget" .. i].new()
        assert(inst.ChildA ~= nil and inst.ChildA._alpha == 0, "Displaced widget missing ChildA stub")
        inst.ChildA:setLeftRight(true, false, 0, 10)
        inst.ChildA.NestedSubWidget:setAlpha(0.5)
        assert(inst.ChildA.NestedSubWidget._alpha == 0.5, "Nested inert stub setAlpha failed")
    end
''')
mem_peak = mem_vm.eval('collectgarbage("count")')
mem_vm.execute('collectgarbage("collect")')
mem_after_gc = mem_vm.eval('collectgarbage("count")')
assert (mem_after_gc - mem_before) < 120.0, \
    f'Excessive LUI memory retained: +{mem_after_gc - mem_before:.1f} KiB (peak +{mem_peak - mem_before:.1f} KiB)'

print('HUD lifecycle: AddHUDWidgets chaining/late-CSC, nil-controller snapshot guard, snapshot fault recovery, '
      'stock widget child-field gap-filling, StartMenu_Main/UIFrame resilience, frontend preset key guard, '
      f'and LUI memory budget (+{mem_after_gc - mem_before:.1f} KiB retained) passed.')
