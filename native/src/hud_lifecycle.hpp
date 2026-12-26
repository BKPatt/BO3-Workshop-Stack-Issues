#pragma once
#include <string_view>

namespace hud_lifecycle {
// HUD_FirstSnapshot_Zombie is the engine's HUD-ready boundary.
// 1. A replacement may omit AddHUDWidgets; keep the winning constructor and
//    dispatch each installed extension once per live HUD, including modules
//    loaded from CSC after that HUD's first snapshot.
// 2. Gap-fill missing stock-guaranteed child subwidgets recorded in
//    _G.BO3StackStockWidgetFields (only for mod-replaced widgets and map HUD
//    contracts) with lightweight pure-Lua inert stubs sharing one VM-wide
//    metatable (zero C++ LUIElement allocations or per-stub closures).
// 3. Fault-isolate HUD_FirstSnapshot_Zombie (including defaulting nil
//    controller in Engine.GetModelForController during the snapshot callback,
//    recovering T7HudMenuGameMode parenting/construction on error, and
//    returning normally so outer HUD_FirstSnapshot always sets
//    hud.firstSnapshotProcessed = true and prevents cl_paused = 1 deadlocks).
// 4. Guard LUI.createMenu.StartMenu_Main (including late reassignments inside
//    HUD_FirstSnapshot_Zombie) and LUI.UIFrame.changeFrameWidget so missing or
//    throwing pause-tab widgets fall back cleanly instead of stranding the
//    player on an unclosable opaque background.
//
// Initialized at most once per LUI VM (`source`); subsequent HUD/Pause module
// loads invoke `refresh_source` without recompiling the lifecycle closures.
inline constexpr std::string_view refresh_source=
    "local s=rawget(_G,'BO3StackHudLifecycle') if type(s)=='table' and type(s.refresh)=='function' then s.refresh() end";

inline constexpr std::string_view source=R"lua(
local s=rawget(_G, "BO3StackHudLifecycle")
if not s then
    s={
        huds=setmetatable({}, {__mode="k"}),
        wrappedCtors=setmetatable({}, {__mode="k"}),
        wrappedFrames=setmetatable({}, {__mode="k"}),
        knownChildFields={
            fullscreenContainer=true,
            feFooterContainerNOTLobby=true,
            feRightContainerWithoutRightBoxes0=true,
            cac3dTitleIntermediary0=true,
            titleLabel=true,
            topBorder=true,
            skull=true,
            glow=true,
            healthbar=true,
            keyPrompt=true,
        },
        nonChildKeys={
            id=true, soundSet=true, buttonModel=true, anyChildUsesUpdateState=true,
            clipsPerState=true, navigation=true, framedWidget=true, widgetType=true,
            spacing=true, scrollAnimationTime=true, filter=true, loopEdges=true,
            activeWidgetInPlace=true, firstElementXOffset=true, firstElementYOffset=true,
            placeMovedElementOnEnd=true, usingStencil=true, m_eventHandlers=true,
            m_focusable=true, m_inputDisabled=true, m_disableNavigation=true,
            linkedElementModels=true, elementModelBindings=true, occludedBy=true,
            AAEPerkSlotWidget=true, AAEWidgets=true, _parent=true,
        },
        inStartMenuDepth=0,
    }

    local unpack=unpack or table.unpack
    local function pack(...) return {n=select("#", ...), ...} end
    local function noop() end

    local function recordError(stage, err)
        local msg=tostring(stage)..": "..tostring(err)
        local list=rawget(_G, "BO3StackHudLifecycleErrors")
        if type(list)~="table" then
            list={}
            rawset(_G, "BO3StackHudLifecycleErrors", list)
        end
        if #list<32 then list[#list+1]=msg end
        local report=rawget(_G, "BO3StackReportError")
        if type(report)=="function" then pcall(report, msg) end
    end
    s.recordError=recordError

    local inertMethods={
        setAlpha=function(self, a) if type(self)=="table" then rawset(self, "_alpha", a) end end,
        setLeftRight=noop, setTopBottom=noop, setRGB=noop, setScale=noop, setZRot=noop,
        setXRot=noop, setYRot=noop, setText=noop, setTTF=noop, setAlignment=noop,
        setImage=noop, setMaterial=noop, setShaderVector=noop, setState=noop,
        mergeStateConditions=noop, subscribeToModel=noop, subscribeToGlobalModel=noop,
        linkToElementModel=noop, registerEventHandler=noop, addElement=noop, close=noop,
        beginAnimation=noop, completeAnimation=noop, processEvent=noop, makeFocusable=noop,
        setHandleMouse=noop, setUseStencil=noop, setOwner=noop, setWidgetType=noop,
        setDataSource=noop, setHorizontalCount=noop, setVerticalCount=noop,
        AddButtonCallbackFunction=noop, updateState=noop, playClip=noop,
    }

    local inertStubMt
    local function makeInertStub(depth)
        return setmetatable({_alpha=0, _inertDepth=depth or 0}, inertStubMt)
    end
    inertStubMt={
        __index=function(t, key)
            local m=inertMethods[key]
            if m~=nil then return m end
            if type(LUI)=="table" then
                if type(LUI.UIElement)=="table" and type(LUI.UIElement[key])=="function" then return noop end
                if type(LUI.UIList)=="table" and type(LUI.UIList[key])=="function" then return noop end
            end
            local lvl=rawget(t, "_inertDepth") or 0
            if lvl<4 and type(key)=="string" and not s.nonChildKeys[key] and
               (s.knownChildFields[key] or string.match(key, "^[A-Z]")~=nil) then
                local child=makeInertStub(lvl+1)
                rawset(t, key, child)
                return child
            end
            return nil
        end
    }
    s.inertStubMt=inertStubMt
    s.makeInertElement=makeInertStub

    local function makeRealFallbackElement()
        local elem=(type(LUI)=="table" and type(LUI.UIElement)=="table" and type(LUI.UIElement.new)=="function")
            and LUI.UIElement.new() or makeInertStub(0)
        if type(elem.setLeftRight)=="function" then pcall(elem.setLeftRight, elem, true, false, 0, 0) end
        if type(elem.setTopBottom)=="function" then pcall(elem.setTopBottom, elem, true, false, 0, 0) end
        if type(elem.setAlpha)=="function" then pcall(elem.setAlpha, elem, 0) end
        return elem
    end

    local function fillMissingFields(inst, fields)
        if (type(inst)~="table" and type(inst)~="userdata") or type(fields)~="table" then return end
        for i=1, #fields do
            local key=fields[i]
            if type(key)=="string" and key~="" and not s.nonChildKeys[key] then
                s.knownChildFields[key]=true
                local ok, cur=pcall(function() return inst[key] end)
                if ok and cur==nil then
                    local stub=makeInertStub(0)
                    pcall(function() inst[key]=stub end)
                end
            end
        end
    end
    s.fillMissingFields=fillMissingFields

    local function currentMapName()
        if type(Engine)=="table" and type(Engine.GetCurrentMap)=="function" then
            local ok, m=pcall(Engine.GetCurrentMap)
            if ok and type(m)=="string" and m~="" then return m end
        end
        return nil
    end

    local function syncStockFields()
        local reg=rawget(_G, "BO3StackStockWidgetFields")
        if type(reg)~="table" then return end
        for target, fields in pairs(reg) do
            if type(target)=="string" and type(fields)=="table" then
                for i=1, #fields do
                    local f=fields[i]
                    if type(f)=="string" and f~="" then s.knownChildFields[f]=true end
                end
                local clsName=string.match(target, "^CoD%.(.+)$")
                if clsName and type(CoD)=="table" then
                    local cls=rawget(CoD, clsName)
                    if type(cls)=="table" and type(cls.new)=="function" and not s.wrappedCtors[cls.new] then
                        local origNew=cls.new
                        local targetKey=target
                        local wrapped=function(...)
                            local res=pack(origNew(...))
                            if res[1]~=nil then
                                local latest=rawget(_G, "BO3StackStockWidgetFields")
                                fillMissingFields(res[1], type(latest)=="table" and latest[targetKey] or fields)
                            end
                            return unpack(res, 1, res.n)
                        end
                        s.wrappedCtors[wrapped]=true
                        cls.new=wrapped
                    end
                else
                    local menuName=string.match(target, "^LUI%.createMenu%.(.+)$")
                    if menuName and menuName~="StartMenu_Main" and type(LUI)=="table" and type(LUI.createMenu)=="table" then
                        local origCreate=rawget(LUI.createMenu, menuName)
                        if type(origCreate)=="function" and not s.wrappedCtors[origCreate] then
                            local targetKey=target
                            local isHud=string.sub(menuName, 1, 6)=="T7Hud_"
                            local wrapped=function(...)
                                local res=pack(origCreate(...))
                                if res[1]~=nil then
                                    local latest=rawget(_G, "BO3StackStockWidgetFields")
                                    fillMissingFields(res[1], type(latest)=="table" and latest[targetKey] or fields)
                                    if isHud and type(latest)=="table" then
                                        local map=currentMapName()
                                        if map then
                                            local mapFields=latest["LUI.createMenu.T7Hud_"..map]
                                            if type(mapFields)=="table" then fillMissingFields(res[1], mapFields) end
                                        end
                                    end
                                end
                                return unpack(res, 1, res.n)
                            end
                            s.wrappedCtors[wrapped]=true
                            LUI.createMenu[menuName]=wrapped
                        end
                    end
                end
            end
        end
    end
    s.syncStockFields=syncStockFields

    local function resolveWidgetClass(spec)
        if type(spec)=="table" then return spec end
        if type(spec)~="string" or spec=="" then return nil end
        if type(LUI)=="table" and type(LUI.getTableFromPath)=="function" then
            local ok, tbl=pcall(LUI.getTableFromPath, spec)
            if ok and type(tbl)=="table" then return tbl end
        end
        local cur=_G
        for part in string.gmatch(spec, "[^%.]+") do
            if type(cur)~="table" then return nil end
            cur=cur[part]
        end
        return type(cur)=="table" and cur or nil
    end

    local function makeSafeChangeFrameWidget(origChange)
        return function(frame, widgetArg, ...)
            local activeGuard=(s.inStartMenuDepth>0) or (type(frame)=="table" and frame._bo3stackGuardFrame==true)
                or (type(frame)=="userdata" and s.wrappedFrames[frame]==true)
            if not activeGuard then
                return origChange(frame, widgetArg, ...)
            end
            local cls=resolveWidgetClass(widgetArg)
            if type(cls)=="table" and type(cls.new)=="function" then
                local res=pack(pcall(origChange, frame, widgetArg, ...))
                if res[1] then return unpack(res, 2, res.n) end
                recordError("StartMenu.changeFrameWidget", res[2])
            elseif widgetArg~=nil then
                recordError("StartMenu.changeFrameWidget", "missing tab widget "..tostring(widgetArg))
            else
                recordError("StartMenu.changeFrameWidget", "nil tab widget")
            end
            if type(CoD)=="table" and type(CoD.StartMenu_GameOptions_ZM)=="table" and
               type(CoD.StartMenu_GameOptions_ZM.new)=="function" and
               widgetArg~="CoD.StartMenu_GameOptions_ZM" and widgetArg~=CoD.StartMenu_GameOptions_ZM then
                local fok, fres=pcall(origChange, frame, "CoD.StartMenu_GameOptions_ZM", ...)
                if fok then return fres end
            end
            local fallbackCls={
                new=function()
                    local e=makeRealFallbackElement()
                    pcall(function() e.id="BO3StackFallbackTab" end)
                    return e
                end
            }
            if type(CoD)=="table" then rawset(CoD, "BO3StackFallbackTab", fallbackCls) end
            local eok, eres=pcall(origChange, frame, type(CoD)=="table" and "CoD.BO3StackFallbackTab" or fallbackCls, ...)
            if eok then return eres end
            local tok, tres=pcall(origChange, frame, fallbackCls, ...)
            if tok then return tres end
            if (type(frame)=="table" or type(frame)=="userdata") and type(frame.addElement)=="function" then
                local built=fallbackCls.new()
                pcall(function()
                    if frame.framedWidget and type(frame.framedWidget.close)=="function" then frame.framedWidget:close() end
                    frame.framedWidget=built
                    frame:addElement(built)
                end)
            end
        end
    end
)lua" R"lua(
    local function guardUIFrame()
        if type(LUI)~="table" or type(LUI.UIFrame)~="table" then return end
        if type(LUI.UIFrame.changeFrameWidget)=="function" and LUI.UIFrame.changeFrameWidget~=s.wrappedChangeFrameWidget then
            local origChange=LUI.UIFrame.changeFrameWidget
            s.wrappedChangeFrameWidget=makeSafeChangeFrameWidget(origChange)
            LUI.UIFrame.changeFrameWidget=s.wrappedChangeFrameWidget
        end
        if type(LUI.UIFrame.new)=="function" and LUI.UIFrame.new~=s.wrappedUIFrameNew then
            local origFrameNew=LUI.UIFrame.new
            s.wrappedUIFrameNew=function(...)
                local frame=origFrameNew(...)
                if frame~=nil and s.inStartMenuDepth>0 then
                    if type(frame)=="table" then
                        frame._bo3stackGuardFrame=true
                        if type(LUI.UIFrame.changeFrameWidget)~="function" and type(frame.changeFrameWidget)=="function" and not s.wrappedFrames[frame] then
                            local instOrig=frame.changeFrameWidget
                            frame.changeFrameWidget=makeSafeChangeFrameWidget(instOrig)
                            s.wrappedFrames[frame]=true
                        end
                    elseif type(frame)=="userdata" then
                        s.wrappedFrames[frame]=true
                    end
                end
                return frame
            end
            LUI.UIFrame.new=s.wrappedUIFrameNew
        end
    end

    local function buildEmergencyStartMenu(controller)
        local ctrl=type(controller)=="number" and controller or 0
        local menu=nil
        if type(CoD)=="table" and type(CoD.Menu)=="table" and type(CoD.Menu.NewForUIEditor)=="function" then
            local ok, m=pcall(CoD.Menu.NewForUIEditor, "StartMenu_Main")
            if ok then menu=m end
        end
        if menu==nil then menu=makeRealFallbackElement() end
        pcall(function() menu.id="Menu.StartMenu_Main" end)
        if type(menu.setOwner)=="function" then pcall(menu.setOwner, menu, ctrl) end
        if type(menu.setLeftRight)=="function" then pcall(menu.setLeftRight, menu, true, true, 0, 0) end
        if type(menu.setTopBottom)=="function" then pcall(menu.setTopBottom, menu, true, true, 0, 0) end
        local function closeEmergency(m, c)
            local useCtrl=type(c)=="number" and c or ctrl
            if type(Engine)=="table" and type(Engine.LockInput)=="function" then pcall(Engine.LockInput, useCtrl, false) end
            if type(StartMenuGoBack)=="function" then pcall(StartMenuGoBack, m, useCtrl)
            elseif type(GoBack)=="function" then pcall(GoBack, m, useCtrl) end
            return true
        end
        if type(menu.AddButtonCallbackFunction)=="function" and type(Enum)=="table" and type(Enum.LUIButton)=="table" then
            pcall(menu.AddButtonCallbackFunction, menu, menu, ctrl, Enum.LUIButton.LUI_KEY_XBB_PSCIRCLE, "ESCAPE",
                function(_, m, c) return closeEmergency(m, c) end, function() return false end, false)
            pcall(menu.AddButtonCallbackFunction, menu, menu, ctrl, Enum.LUIButton.LUI_KEY_START, "M",
                function(_, m, c) return closeEmergency(m, c) end, function() return false end, false)
        end
        if type(CoD)=="table" and type(CoD.StartMenu_GameOptions_ZM)=="table" and
           type(CoD.StartMenu_GameOptions_ZM.new)=="function" and type(menu.addElement)=="function" then
            local ok, opts=pcall(CoD.StartMenu_GameOptions_ZM.new, menu, ctrl)
            if ok and opts~=nil then
                pcall(menu.addElement, menu, opts)
                pcall(function() menu.GameOptions=opts end)
            end
        end
        return menu
    end

    local function cleanupPartialStartMenu(partial, controller)
        local ctrl=type(controller)=="number" and controller or 0
        if partial~=nil then
            pcall(function()
                if partial.timerlock and type(partial.timerlock.close)=="function" then
                    partial.timerlock:close()
                    partial.timerlock=nil
                end
            end)
            pcall(function()
                if partial.BlackBG and type(partial.BlackBG.setAlpha)=="function" then
                    partial.BlackBG:setAlpha(0)
                end
            end)
            pcall(function()
                if type(partial.close)=="function" then partial:close() end
            end)
        end
        if type(Engine)=="table" and type(Engine.LockInput)=="function" then
            pcall(Engine.LockInput, ctrl, false)
        end
    end

    local function guardStartMenu()
        guardUIFrame()
        if type(LUI)~="table" or type(LUI.createMenu)~="table" then return end
        local cur=rawget(LUI.createMenu, "StartMenu_Main")
        if type(cur)~="function" or cur==s.wrappedStartMenu then return end
        if s.fallbackStartMenu==nil and s.origStartMenu~=nil then
            s.fallbackStartMenu=s.origStartMenu
        elseif s.fallbackStartMenu==nil then
            s.fallbackStartMenu=cur
        end
        local target=cur
        s.origStartMenu=target
        s.wrappedStartMenu=function(controller, ...)
            syncStockFields()
            guardUIFrame()
            local createdMenu=nil
            local origNewForUIEditor=nil
            if type(CoD)=="table" and type(CoD.Menu)=="table" and type(CoD.Menu.NewForUIEditor)=="function" then
                origNewForUIEditor=CoD.Menu.NewForUIEditor
                CoD.Menu.NewForUIEditor=function(name, ...)
                    local m=origNewForUIEditor(name, ...)
                    if name=="StartMenu_Main" then createdMenu=m end
                    return m
                end
            end
            s.inStartMenuDepth=s.inStartMenuDepth+1
            local res=pack(pcall(target, controller, ...))
            s.inStartMenuDepth=s.inStartMenuDepth-1
            if s.inStartMenuDepth<0 then s.inStartMenuDepth=0 end
            if origNewForUIEditor~=nil then CoD.Menu.NewForUIEditor=origNewForUIEditor end
            if res[1] and res[2]~=nil then
                local reg=rawget(_G, "BO3StackStockWidgetFields")
                if type(reg)=="table" and type(reg["LUI.createMenu.StartMenu_Main"])=="table" then
                    fillMissingFields(res[2], reg["LUI.createMenu.StartMenu_Main"])
                end
                return unpack(res, 2, res.n)
            end
            recordError("StartMenu_Main", res[2])
            cleanupPartialStartMenu(createdMenu, controller)
            if type(s.fallbackStartMenu)=="function" and s.fallbackStartMenu~=target then
                local fbCreated=nil
                if origNewForUIEditor~=nil then
                    CoD.Menu.NewForUIEditor=function(name, ...)
                        local m=origNewForUIEditor(name, ...)
                        if name=="StartMenu_Main" then fbCreated=m end
                        return m
                    end
                end
                s.inStartMenuDepth=s.inStartMenuDepth+1
                local fb=pack(pcall(s.fallbackStartMenu, controller, ...))
                s.inStartMenuDepth=s.inStartMenuDepth-1
                if s.inStartMenuDepth<0 then s.inStartMenuDepth=0 end
                if origNewForUIEditor~=nil then CoD.Menu.NewForUIEditor=origNewForUIEditor end
                if fb[1] and fb[2]~=nil then
                    return unpack(fb, 2, fb.n)
                end
                recordError("StartMenu_Main.fallback", fb[2])
                cleanupPartialStartMenu(fbCreated, controller)
            end
            return buildEmergencyStartMenu(controller)
        end
        LUI.createMenu.StartMenu_Main=s.wrappedStartMenu
    end
    s.guardStartMenu=guardStartMenu

    local function invoke(hud, event, callback)
        local state=s.huds[hud]
        if not state then
            state={event=event, called=setmetatable({}, {__mode="k"})}
            s.huds[hud]=state
            local ok, close=pcall(function() return hud.close end)
            if ok and type(close)=="function" then
                pcall(function()
                    hud.close=function(self, ...)
                        s.huds[self]=nil
                        return close(self, ...)
                    end
                end)
            end
        end
        if not callback or state.called[callback] then return end
        state.called[callback]=true
        return callback(hud, event)
    end
    local function dispatch(hud, event) return invoke(hud, event, s.callback) end
    local function safeDispatch(hud, event)
        local ok, err=pcall(dispatch, hud, event)
        if not ok then recordError("AddHUDWidgets", err) end
    end

    local function recoverHudGameMode(hud, controller)
        if type(hud)~="table" and type(hud)~="userdata" then return end
        local ctrl=type(controller)=="number" and controller or 0
        local okGm, gm=pcall(function() return hud.T7HudMenuGameMode end)
        if not okGm then return end
        if gm==nil and type(LUI)=="table" and type(LUI.createMenu)=="table" then
            local map=currentMapName()
            local candidates={}
            local seen={}
            local function addCandidate(fn)
                if type(fn)=="function" and not seen[fn] then
                    seen[fn]=true
                    candidates[#candidates+1]=fn
                end
            end
            if map=="zm_zod" then addCandidate(LUI.createMenu.T7Hud_ZM) end
            if map then addCandidate(LUI.createMenu["T7Hud_"..map]) end
            addCandidate(LUI.createMenu.T7Hud_ZM)
            addCandidate(LUI.createMenu.T7Hud_zm_factory)
            for i=1, #candidates do
                local cok, built=pcall(candidates[i], ctrl)
                if cok and built~=nil then
                    gm=built
                    pcall(function() hud.T7HudMenuGameMode=built end)
                    break
                end
            end
        end
        if gm~=nil then
            local _, container=pcall(function() return hud.HudSize_Container end)
            local target=container or hud
            if target~=hud then
                local pok, parent=pcall(function()
                    return type(target.getParent)=="function" and target:getParent() or nil
                end)
                if pok and parent==nil and type(hud.addElement)=="function" then
                    pcall(hud.addElement, hud, target)
                end
            end
            local gpok, gmParent=pcall(function()
                return type(gm.getParent)=="function" and gm:getParent() or nil
            end)
            if gpok and gmParent==nil and type(target.addElement)=="function" then
                pcall(target.addElement, target, gm)
            end
        end
    end

    s.refresh=function()
        syncStockFields()
        guardStartMenu()
        if CoD and CoD.DemoUtility and type(CoD.DemoUtility.AddHUDWidgets)=="function" then
            if CoD.DemoUtility.AddHUDWidgets~=s.dispatch then
                local callback=CoD.DemoUtility.AddHUDWidgets
                s.callback=callback
                -- A later module may capture this function as its original callback.
                -- Bind that capture to this callback, never to the mutable latest one.
                s.dispatch=function(hud, event) return invoke(hud, event, callback) end
                CoD.DemoUtility.AddHUDWidgets=s.dispatch
            end
        end
        if type(HUD_FirstSnapshot_Zombie)=="function" and HUD_FirstSnapshot_Zombie~=s.snapshot then
            local original=HUD_FirstSnapshot_Zombie
            s.snapshot=function(hud, event, ...)
                syncStockFields()
                guardStartMenu()
                local ctrl=(type(event)=="table" and type(event.controller)=="number") and event.controller or nil
                local prevGetModel=nil
                if ctrl~=nil and type(Engine)=="table" and type(Engine.GetModelForController)=="function" then
                    prevGetModel=Engine.GetModelForController
                    Engine.GetModelForController=function(c, ...)
                        if c==nil then c=ctrl end
                        return prevGetModel(c, ...)
                    end
                end
                local result=pack(pcall(original, hud, event, ...))
                if prevGetModel~=nil then
                    Engine.GetModelForController=prevGetModel
                end
                syncStockFields()
                guardStartMenu()
                if not result[1] then
                    recordError("HUD_FirstSnapshot_Zombie", result[2])
                    recoverHudGameMode(hud, ctrl)
                end
                safeDispatch(hud, event)
                if result[1] then
                    return unpack(result, 2, result.n)
                end
            end
            HUD_FirstSnapshot_Zombie=s.snapshot
        end
        -- A module may be required from CSC after the first snapshot. Register its
        -- subscription against the existing HUD rather than waiting for a new match.
        for hud, state in pairs(s.huds) do safeDispatch(hud, state.event) end
    end

    rawset(_G, "BO3StackHudLifecycle", s)
end

s.refresh()
)lua";
}
