"""Run the production front-end Lua against a small BO3 UI/engine fixture.

Requires lupa with Lua 5.1 (py -3.11 has it); independent of the legacy
launcher tests.
"""
from pathlib import Path
import re
from lupa.lua51 import LuaRuntime

root = Path(__file__).resolve().parents[1]
source = (root / 'workshop/ui/bo3stack/frontend.lua').read_text()
embedded = root / 'native/build/generated/frontend_source.hpp'
if embedded.exists():
    assert ''.join(re.findall(r'R"stackui\((.*?)\)stackui"', embedded.read_text(), re.S)) == source, \
        'Embedded UI differs from production Lua; rebuild native first'
lua = LuaRuntime()
lua.execute(r'''
map = 'core_frontend'
calls = {}
presetCalls = {}
snapshotCalls = {}
savedPresets = {}
active = {{id='111', title='Alpha'}, {id='222', title='Beta'}}
activeSettings = ''
activeRanking = 'v2'
available = {{id='111', title='Alpha'}, {id='222', title='Beta'}, {id='333', title='Charlie with a very long Workshop title that will not fit'}}
groups = {{key='weapons', label='Weapons', description='Weapons.'}, {key='audio', label='Audio', description='Sound.'},
    {key='scripts', label='Scripts', description='Scripts.'}}
controllerModel = {}
controllerBindings = {
    primary_button_image='xenonbutton_a', secondary_button_image='xenonbutton_b',
    alt1_button_image='xenonbutton_x', alt2_button_image='xenonbutton_y',
    back_button_image='xenonbutton_back', start_button_image='xenonbutton_start',
    left_shoulder_button_image='xenonbutton_lb', right_shoulder_button_image='xenonbutton_rb',
    left_trigger_button_image='xenonbutton_lt', right_trigger_button_image='xenonbutton_rt',
    left_stick_button_image='ui_button_xenon_stick_ani_32_Ldown',
    right_stick_button_image='ui_button_xenon_stick_ani_32_Rdown',
    dpad_ud_button_image='xenonbutton_dpad_ud', dpad_lr_button_image='xenonbutton_dpad_lr'
}
Engine = {
    GetCurrentMap=function() return map end,
    Mods_Lists_UpdateMods=function() end,
    GetGlobalModel=function() return {} end,
    GetModelForController=function() return {} end,
    CreateModel=function(_, path) return {path=path} end,
    GetModel=function(root, path)
        if root==controllerModel then
            assert(controllerBindings[path], 'Unknown stock controller image model: '..path)
            return {path=path,value=controllerBindings[path]}
        end
        return {path=path}
    end,
    GetModelValue=function(model) return model.value end,
    SetModelValue=function(model,value) model.value=value end,
    UnsubscribeAndFreeModel=function() end,
    OpenURL=function(url) openedURL=url end,
    LastInput_Gamepad=function() return gamepadInput or false end
}
local function unhex(value) return (string.gsub(value,'..',function(h) return string.char(tonumber(h,16)) end)) end
local function fill(item, selection)
    local ids,settings,ranking=string.match(selection,'^(.-)|(.-)|(.*)$')
    assert(ids, 'Preset selection lacks settings/ranking: '..selection)
    item.mods={}; item.settings=settings; item.ranking=ranking
    for id in string.gmatch(ids,'[^,]+') do
        for _,mod in ipairs(available) do if mod.id==id then table.insert(item.mods,{id=mod.id,title=mod.title}) end end
    end
end
function require(request)
    if request == 'bo3stack/state' then
        table.insert(snapshotCalls,request)
        BO3StackNativeState = {active=active, available=available, settings=activeSettings,
            ranking=activeRanking, groups=groups, version='1.1.5'}
        return true
    end
    if string.sub(request,1,17) == 'bo3stack/presets/' then
        local command=string.sub(request,18)
        table.insert(presetCalls,command)
        if failPresetTransport then return false end
        local result={ok=true,items=savedPresets,selected='',message=''}
        if failPresetWrite and command~='list' then
            result.ok=false;result.message='Disk write failed'
        elseif command~='list' then
            local action,key,rest=string.match(command,'^([^/]+)/([^/]+)/(.*)$')
            if not action then action,key=string.match(command,'^([^/]+)/([^/]+)$') end
            local item
            for _,candidate in ipairs(savedPresets) do if candidate.id==key then item=candidate end end
            if action=='save' then
                local name=unhex(key)
                for _,candidate in ipairs(savedPresets) do if candidate.name==name then result.ok=false;result.message='Name exists' end end
                if result.ok then
                    nextPresetId=(nextPresetId or 0)+1
                    item={id=tostring(nextPresetId),name=name}
                    fill(item,rest)
                    table.insert(savedPresets,item)
                    result.selected=item.id;result.message='Saved.'
                end
            elseif action=='replace' then fill(item,rest);result.selected=item.id;result.message='Replaced.'
            elseif action=='rename' then item.name=unhex(rest);result.selected=item.id;result.message='Renamed.'
            elseif action=='delete' then
                for index,candidate in ipairs(savedPresets) do if candidate==item then table.remove(savedPresets,index);break end end
                result.message='Deleted.'
            end
        end
        BO3StackPresetResult=result
        return true
    end
    if string.sub(request,1,19) == 'bo3stack/join-sync/' then
        table.insert(joinCalls,string.sub(request,20))
        BO3StackJoinStatus=joinStatus
        return true
    end
    table.insert(calls, request)
    if rejectApply then BO3StackApplyError=applyError end
    if request == 'bo3stack/disable' and not rejectApply then BO3StackDisableReloads=disableReloads end
    return not rejectApply
end
Enum = {LUIAlignment={LUI_ALIGNMENT_LEFT=0}, LUIButton={}}
Enum.LUIButtonFlags={FLAG_DOWN=1}
setmetatable(Enum.LUIButton, {__index=function(_, key) return key end})
DataSources = {Controller={getModel=function() return controllerModel end}}
DataSourceHelpers = {ListSetup=function(_, fn) return fn end}
local methods = {}
for _, name in ipairs({'setLeftRight','setTopBottom','setTTF','setAlignment','setHandleMouse',
    'makeFocusable','setOwner','setClass','setUseStencil','setHorizontalCount','setVerticalCount','close'}) do
    methods[name]=function() end
end
function methods:setRGB(r,g,b) self.rgb={r,g,b} end
function methods:setText(value) self.text = value end
function methods:setImage(value) self.image = value end
function methods:setMaterial(value) self.material = value end
function methods:setShaderVector(index, saturation) self.saturation = saturation end
function methods:close() self.closed=true; self.subscriptions={} end
function methods:setAlpha(value) self.alpha = value end
function methods:setWidgetType(widget) self.widgetType=widget end
function methods:getModel() return self.model end
function methods:linkToElementModel(owner, key, _, fn) table.insert(owner.links, {key=key, fn=fn}) end
function methods:setDataSource(source)
    -- BO3 ListSetup owns/frees this root. Popup prompts must not be descendants.
    assert(not self.menu or not self.menu.buttonModel or
        string.sub(self.menu.buttonModel.path,1,#source+1)~=source..'.', 'List cleanup would free the popup button model twice')
    self.source=source; self:updateDataSource()
end
function methods:updateDataSource()
    self.rows=DataSources[self.source]()
    self.widgets={}
    for _, row in ipairs(self.rows) do
        local widget=self.widgetType.new(self.menu,0)
        widget.model=row.models
        for _, link in ipairs(widget.links) do link.fn({value=row.models[link.key]}) end
        table.insert(self.widgets,widget)
    end
    self.selected=nil
    -- Like LUI, a rebuilt list announces its first focused row.
    if self.rows[1] then self:findItem({id=self.rows[1].models.id}) end
end
function methods:findItem(model)
    for _, widget in ipairs(self.widgets) do
        if widget.model.id==model.id then
            self.selected=model.id
            if self.events.list_item_gain_focus then self.events.list_item_gain_focus(widget,{}) end
            return true
        end
    end
end
-- Native list navigation: focus moves to a neighbouring row.
function methods:navigate(delta)
    for index, widget in ipairs(self.widgets) do
        if widget.model.id==self.selected then
            local target=self.widgets[index+delta]
            if target then self:findItem({id=target.model.id}) end
            return
        end
    end
end
function methods:registerEventHandler(event, fn) self.events[event]=fn end
function methods:addElement(element) table.insert(self.children, element) end
function methods:AddButtonCallbackFunction(_, _, key, _, fn) self.keys[key]=fn end
function methods:processEvent(event)
    if self.events[event.name] then return self.events[event.name](self,event) end
end
function methods:subscribeToModel(model, fn, immediate)
    if model.path then self.subscriptions[model.path]=fn end
    if immediate ~= false then fn(model) end
end
function element() return setmetatable({children={}, events={}, keys={}, subscriptions={}, links={}}, {__index=methods}) end
-- BO3's own MODS and lobby menus, which turning Workshop Stack off restores.
stockModsMenu=function() return 'stock mods' end
stockLobby=function() return element() end
LUI = {createMenu={MenuModsLoad=stockModsMenu, Lobby=stockLobby}, UIElement={new=element}, UIImage={new=element,GetCachedMaterial=function(name) return name end}, UIText={new=element},
    UIList={new=function(menu) local list=element(); list.menu=menu; return list end},
    OverrideFunction_CallOriginalSecond=function(owner,name,callback)
        local original=owner[name]
        owner[name]=function(self,...)
            callback(self,...)
            if original then return original(self,...) end
        end
    end}
CoD = {useController=true, Menu={NewForUIEditor=element, SetButtonLabel=function() end, AddKeyPressStateModel=function() end},
    BitUtility={IsBitwiseAndNonZero=function(value,flag) return value==flag end},
    SafeGetModelValue=function(model,key) return model[key] end}
function InheritFrom() return {} end
function RegisterImage(name) return name end
function GoBack(menu)
    closed=menu
    if menu.parentMenu then menu.parentMenu.occludedBy=nil end
end
function OpenPopup(parent,name)
    opened=name
    if name~='BO3StackLoadedMods' then
        popup=LUI.createMenu[name](0)
        popup.parentMenu=parent
        parent.occludedBy=popup
    end
end
''')
lua.execute(source)
lua.globals().frontendSource = source
lua.execute(r'''
local S = BO3StackUI
local keys = Enum.LUIButton
local function hasText(owner, expected)
    if owner.alpha==0 then return false end
    if owner.text==expected then return true end
    for _,child in ipairs(owner.children) do if hasText(child,expected) then return true end end
    return false
end
local function findText(owner, pattern)
    if owner.alpha==0 then return nil end
    if owner.text and string.find(owner.text,pattern,1,true) then return owner.text end
    for _,child in ipairs(owner.children) do
        local found=findText(child,pattern)
        if found then return found end
    end
end
local function hasImage(owner, expected)
    if owner.alpha==0 then return false end
    if owner.image and (not expected or owner.image==expected) then
        assert(owner.material=='uie_saturation_normal' and owner.saturation==1, 'Controller icon lost its native colors')
        return true
    end
    for _,child in ipairs(owner.children) do if hasImage(child,expected) then return true end end
    return false
end
local function inputSource(owner, source)
    -- Stock LUI broadcasts this event through the element tree. A prompt must
    -- not consume it and prevent sibling prompts from receiving the change.
    assert(not owner:processEvent({name='input_source_changed',source=source}))
    for _,child in ipairs(owner.children) do inputSource(child,source) end
end
local function clickButton(owner, title)
    for _, child in ipairs(owner.children) do
        if child.label and (child.title==title or child.label.text==title) then
            assert(child.events.button_action, 'LUI LeftMouseUp would bubble into the parent action')
            child.events.button_action()
            return
        end
    end
    error('Missing button: '..title)
end
local function clickRow(list, id)
    for _, widget in ipairs(list.widgets) do
        if widget.model.id==id then
            assert(widget:processEvent({name='button_action',isMouse=true}), 'Row click was not consumed')
            return
        end
    end
    error('Missing row: '..id)
end
local function ids(list)
    local result={}
    for _, row in ipairs(list.rows) do table.insert(result,row.models.id) end
    return table.concat(result,',')
end
local function rowName(list, id)
    for _, row in ipairs(list.rows) do if row.models.id==id then return row.models.name end end
end

-- Pure helpers: ranking wire format, pruning and effective order.
local draftItems={{id='111'},{id='222'},{id='333'}}
local ranking=S.decodeRanking('v2;weapons,222+333+111;scripts,333')
assert(ranking.weapons[1]=='222' and ranking.weapons[3]=='111' and ranking.scripts[1]=='333', 'Ranking decode failed')
assert(S.encodeRanking(ranking,groups)=='v2;weapons,222+333+111;scripts,333', 'Ranking encode not in group order')
local pruned=S.pruneRanking({weapons={'111','222'},audio={'999','222'},scripts={'999'}},draftItems)
assert(pruned.weapons==nil and pruned.audio[1]=='222' and #pruned.audio==1 and pruned.scripts==nil, 'Pruning wrong')
local effective=S.effectiveOrder({weapons={'333'}},'weapons',draftItems)
assert(effective[1].id=='333' and effective[2].id=='111' and effective[3].id=='222', 'Effective order wrong')
assert(S.selectionRequest(draftItems,'333',{},groups)=='111,222,333||v2', 'Default settings mod sent explicitly')
assert(S.selectionRequest(draftItems,'111',{},groups)=='111,222,333|111|v2', 'Chosen settings mod lost')
assert(S.short('abcdefghij',8)=='abcde...' and S.short('abc',8)=='abc', 'Truncation wrong')

-- Editor: input-aware hints follow the last device without side effects.
local menu=S.editor(0)
assert(findText(menu,'Enter: add / pick up') and not hasImage(menu), 'Keyboard hints missing or controller art visible')
local snapshots,applies=#snapshotCalls,#calls
inputSource(menu,0)
assert(not findText(menu,'Enter: add / pick up') and hasImage(menu,'xenonbutton_a') and hasImage(menu,'xenonbutton_rt'),
    'Controller hints did not replace keyboard hints')
assert(hasText(menu,'COMPONENTS') and hasText(menu,'PRESETS'), 'Controller labels kept keyboard shortcuts')
inputSource(menu,1)
assert(findText(menu,'Enter: add / pick up') and not hasImage(menu) and hasText(menu,'COMPONENTS  [C]'), 'Mouse did not restore keyboard hints')
assert(#snapshotCalls==snapshots and #calls==applies, 'Switching input scanned mods or applied')
assert(rowName(menu.primaryList,'333')=='[ + ]  '..string.sub(available[3].title,1,47)..'...', 'Long title not truncated')
assert(rowName(menu.orderList,'222')=='2.  Beta  (settings)', 'Default settings mod not marked')

-- Add from the installed list (keyboard and mouse); a second add is refused.
menu.primaryList:findItem({id='333'})
menu.keys[keys.LUI_KEY_XBA_PSCROSS]()
assert(ids(menu.orderList)=='111,222,333' and #calls==0, 'Add failed or applied')
menu.keys[keys.LUI_KEY_XBA_PSCROSS]()
assert(ids(menu.orderList)=='111,222,333' and findText(menu,'is already number 3'), 'Duplicate add changed membership')
assert(rowName(menu.orderList,'333'):find('(settings)',1,true) and not rowName(menu.orderList,'222'):find('(settings)',1,true),
    'Settings marker did not follow the new last mod')
-- Move with LB/RB on the installed list's focused mod.
menu.keys[keys.LUI_KEY_LB]()
assert(ids(menu.orderList)=='111,333,222', 'Move up failed')

-- Pick-up move mode: confirm picks up, focus movement carries, confirm drops.
menu.keys[keys.LUI_KEY_RIGHT]()
assert(menu.orderList.selected=='333', 'Switching panes lost the selected mod')
menu.keys[keys.LUI_KEY_XBA_PSCROSS]()
assert(findText(menu,'Moving Charlie'), 'Pick up not announced')
menu.orderList:navigate(-1)
assert(ids(menu.orderList)=='333,111,222' and menu.orderList.selected=='333', 'Held mod did not follow focus')
menu.keys[keys.LUI_KEY_XBA_PSCROSS]()
assert(findText(menu,'Placed at 1'), 'Drop not announced')
menu.orderList:navigate(1)
assert(ids(menu.orderList)=='333,111,222', 'Focus moved a dropped mod')
-- Back while holding cancels the move instead of leaving.
menu.orderList:findItem({id='222'})
menu.keys[keys.LUI_KEY_XBA_PSCROSS]()
menu.orderList:navigate(-1); menu.orderList:navigate(-1)
assert(ids(menu.orderList)=='222,333,111', 'Held mod did not move twice')
menu.keys[keys.LUI_KEY_XBB_PSCIRCLE]()
assert(ids(menu.orderList)=='333,111,222' and closed==nil, 'Back did not cancel the held move')
-- Mouse: click picks a row, a click while holding drops onto that row.
clickRow(menu.orderList,'222')
assert(menu.orderList.selected=='222', 'Row click did not select')
menu.keys[keys.LUI_KEY_XBA_PSCROSS]()
clickRow(menu.orderList,'333')
assert(ids(menu.orderList)=='222,333,111', 'Click did not drop the held mod')

-- Settings profile: choose a non-last mod, then toggle back to the default.
menu.orderList:findItem({id='333'})
menu.keys[keys.LUI_KEY_RTRIG]()
assert(rowName(menu.orderList,'333'):find('(settings)',1,true) and findText(menu,'settings and options'), 'Settings choice not shown')
menu.keys[keys.LUI_KEY_RTRIG]()
assert(rowName(menu.orderList,'111'):find('(settings)',1,true), 'Settings did not return to the last mod')
menu.keys[keys.LUI_KEY_RTRIG]()

-- Components: rank weapons, keep in draft.
menu.keys[keys.LUI_KEY_LTRIG]()
local components=popup
assert(opened=='BO3StackComponents' and menu.occludedBy==components, 'Components did not open as a popup')
menu.keys[keys.LUI_KEY_XBY_PSTRIANGLE]()
assert(#calls==0, 'Editor key acted while occluded')
assert(ids(components.primaryList)=='weapons,audio,scripts', 'Groups missing')
assert(rowName(components.primaryList,'weapons')=='Weapons  /  Load order', 'Unranked group not described')
assert(ids(components.orderList)=='222,333,111', 'Group order is not the load order')
components.keys[keys.LUI_KEY_XBA_PSCROSS]()
assert(components.orderList.selected=='222', 'Selecting a group did not enter its order')
components.orderList:findItem({id='111'})
components.keys[keys.LUI_KEY_LB]()
components.keys[keys.LUI_KEY_LB]()
assert(ids(components.orderList)=='111,222,333', 'Group move failed')
assert(rowName(components.primaryList,'weapons')=='Weapons  /  1. Alpha', 'Group summary not updated')
-- Pick up in the group too.
components.keys[keys.LUI_KEY_XBA_PSCROSS]()
components.orderList:navigate(1)
components.keys[keys.LUI_KEY_XBA_PSCROSS]()
assert(ids(components.orderList)=='222,111,333', 'Group pick-up move failed')
-- Other groups are independent.
components.primaryList:findItem({id='audio'})
assert(ids(components.orderList)=='222,333,111', 'Groups share a ranking')
components.primaryList:findItem({id='weapons'})
assert(ids(components.orderList)=='222,111,333', 'Ranking lost when switching groups')
components.keys[keys.LUI_KEY_XBY_PSTRIANGLE]()
assert(closed==components and menu.occludedBy==nil and findText(menu,'Weapons'), 'Keep did not return the ranking')
-- Reopen, change then Back asks before discarding.
closed=nil
menu.keys[keys.LUI_KEY_LTRIG]()
components=popup
components.keys[keys.LUI_KEY_XBX_PSSQUARE]()
components.keys[keys.LUI_KEY_XBB_PSCIRCLE]()
assert(closed==nil and findText(components,'Discard these ranking changes'), 'Back discarded changes without asking')
components.keys[keys.LUI_KEY_XBB_PSCIRCLE]()
assert(closed==components, 'Second Back did not leave')
closed=nil

-- Apply sends order, explicit settings only when non-default, and ranking.
assert(rowName(menu.orderList,'333'):find('(settings)',1,true), 'Settings choice lost across the popup')
clickButton(menu,'APPLY')
menu.keys[keys.LUI_KEY_XBY_PSTRIANGLE]()
assert(#calls==1 and calls[1]=='bo3stack/apply/222,333,111|333|v2;weapons,222+111+333', 'Apply request wrong or double-fired: '..tostring(calls[1]))
clickButton(menu,'REMOVE')
assert(ids(menu.orderList)=='222,333,111', 'Editing remained enabled during Apply')

-- Applied state with ranking/settings opens clean; Apply is a no-op.
calls={}
active={{id='222',title='Beta'},{id='333',title=available[3].title},{id='111',title='Alpha'}}
activeSettings='333'; activeRanking='v2;weapons,222+111+333'
menu=S.editor(0)
menu.keys[keys.LUI_KEY_XBY_PSTRIANGLE]()
assert(#calls==0 and findText(menu,'matches the loaded stack'), 'Unchanged Apply reloaded')
assert(findText(menu,'Component rankings: Weapons'), 'Applied ranking not shown')

-- Removing a mod prunes it from settings and rankings.
menu.orderList:findItem({id='333'})
menu.keys[keys.LUI_KEY_RIGHT]()
menu.orderList:findItem({id='333'})
menu.keys[keys.LUI_KEY_RSTICK_PRESSED]()
assert(ids(menu.orderList)=='222,111' and menu.orderList.selected=='111', 'Remove lost the next row')
assert(rowName(menu.orderList,'111'):find('(settings)',1,true), 'Removed settings mod still chosen')
-- weapons ranking 222+111 now equals the load order: dropped.
assert(findText(menu,'numbered order for all'), 'Pruned no-op ranking still shown')

-- Clear All and Back with unsaved changes need a second press.
menu.keys[keys.LUI_KEY_LSTICK_PRESSED]()
assert(ids(menu.orderList)=='222,111' and findText(menu,'Press Clear All again'), 'Clear did not ask')
menu.keys[keys.LUI_KEY_LSTICK_PRESSED]()
assert(ids(menu.orderList)=='' and menu.primaryList.selected, 'Clear failed or lost focus')
menu.keys[keys.LUI_KEY_XBB_PSCIRCLE]()
assert(closed==nil and findText(menu,'Discard your unapplied changes'), 'Back left without asking')
menu.keys[keys.LUI_KEY_XBX_PSSQUARE]()
assert(ids(menu.orderList)=='222,333,111', 'Reset did not restore the applied stack')
menu.keys[keys.LUI_KEY_XBB_PSCIRCLE]()
assert(closed==menu, 'Back with no changes asked for confirmation')
closed=nil

-- Apply failure shows the native message and re-enables editing.
menu=S.editor(0)
menu.primaryList:findItem({id='111'})
menu.keys[keys.LUI_KEY_LB]()
rejectApply=true; applyError='A selected mod is missing.'
menu.keys[keys.LUI_KEY_XBY_PSTRIANGLE]()
assert(findText(menu,'A selected mod is missing.'), 'Native apply error not shown')
rejectApply=false
menu.keys[keys.LUI_KEY_XBY_PSTRIANGLE]()
assert(#calls==2, 'Editing stayed disabled after a failed Apply')
calls={}

-- Presets: save with a name, load restores order, settings and ranking.
menu=S.editor(0)
menu.keys[keys.LUI_KEY_START]()
local browser=popup
assert(opened=='BO3StackPresets' and findText(browser,'No presets yet'), 'Empty preset list not shown')
browser.keys[keys.LUI_KEY_XBY_PSTRIANGLE]()
local naming=popup
assert(opened=='BO3StackPresetName' and hasText(naming,'Preset 1_'), 'Default name missing')
naming.keys[keys.LUI_KEY_LSTICK_PRESSED]()
for _, letter in ipairs({'M','Y',' ','S'}) do
    local key=letter==' ' and 'SPACE' or letter
    naming.subscriptions['KeyPressBits.'..key]({value=1})
end
naming.keys[keys.LUI_KEY_XBA_PSCROSS]()
assert(closed==naming and #savedPresets==1 and savedPresets[1].name=='MY S', 'Preset not saved by name')
assert(presetCalls[#presetCalls]=='save/'..S.hex('MY S')..'/222,333,111|333|v2;weapons,222+111+333', 'Preset save request wrong')
assert(savedPresets[1].settings=='333' and savedPresets[1].ranking=='v2;weapons,222+111+333', 'Preset lost settings/ranking')
assert(rowName(browser.orderList,'333'):find('(settings)',1,true), 'Preset preview lacks settings marker')
-- Rename.
closed=nil
clickButton(browser,'RENAME')
naming=popup
assert(hasText(naming,'MY S_'), 'Rename did not start from the old name')
naming.subscriptions['KeyPressBits.X']({value=1})
clickButton(naming,'SAVE')
assert(savedPresets[1].name=='MY SX', 'Rename failed')
-- Replace and delete ask first.
browser.keys[keys.LUI_KEY_XBX_PSSQUARE]()
assert(findText(browser,'Press Replace again'), 'Replace did not ask')
browser.keys[keys.LUI_KEY_RSTICK_PRESSED]()
assert(findText(browser,'Press Delete again') and #savedPresets==1, 'Delete did not ask or another action did not cancel')
-- Load into a different draft.
closed=nil
active={{id='111',title='Alpha'}}; activeSettings=''; activeRanking='v2'
menu=S.editor(0)
menu.keys[keys.LUI_KEY_START]()
browser=popup
browser.keys[keys.LUI_KEY_XBA_PSCROSS]()
assert(closed==browser and ids(menu.orderList)=='222,333,111', 'Preset load did not restore order')
assert(rowName(menu.orderList,'333'):find('(settings)',1,true) and findText(menu,'Component rankings: Weapons'),
    'Preset load lost settings or ranking')
menu.keys[keys.LUI_KEY_XBY_PSTRIANGLE]()
assert(calls[#calls]=='bo3stack/apply/222,333,111|333|v2;weapons,222+111+333', 'Loaded preset applied differently')
-- Missing mods refuse to load.
calls={}
menu=S.editor(0)
table.insert(savedPresets[1].mods,{id='999',title='Gone Mod'})
menu.keys[keys.LUI_KEY_START]()
browser=popup
closed=nil
browser.keys[keys.LUI_KEY_XBA_PSCROSS]()
assert(closed==nil and findText(browser,'Cannot load: 1 missing') and ids(menu.orderList)=='111', 'Missing mod preset loaded')
-- Delete after confirmation.
browser.keys[keys.LUI_KEY_RSTICK_PRESSED]()
browser.keys[keys.LUI_KEY_RSTICK_PRESSED]()
assert(#savedPresets==0 and findText(browser,'Deleted.'), 'Delete failed')
-- Write failure keeps the popup and shows the message.
failPresetWrite=true
browser.keys[keys.LUI_KEY_XBY_PSTRIANGLE]()
naming=popup
clickButton(naming,'SAVE')
assert(#savedPresets==0 and browser.occludedBy==naming and findText(naming,'Disk write failed'), 'Failed save closed naming')
failPresetWrite=false

-- Viewer and lobby prompt.
active={{id='222',title='Beta'},{id='111',title='Alpha'}}; activeSettings='222'; activeRanking='v2;audio,111'
local viewer=S.viewer(0)
assert(rowName(viewer.primaryList,'222')=='1.  Beta  (settings)' and findText(viewer,'Audio: Alpha'), 'Viewer lacks settings/ranking')
joinCalls={}; toasts={}; lobbyActive={}; lobbyHost={}
Enum.LobbyType={LOBBY_TYPE_PRIVATE=0, LOBBY_TYPE_GAME=1}
Engine.IsLobbyActive=function(lobby) return lobbyActive[lobby] end
Engine.IsLobbyHost=function(lobby) return lobbyHost[lobby] end
Engine.GetLobbyHostXuid=function() return hostXuid end
Enum.LobbyModule={LOBBY_MODULE_HOST=0, LOBBY_MODULE_CLIENT=1}
sessionClients={}
Engine.LobbyGetSessionClients=function(module, lobby)
    assert(module==Enum.LobbyModule.LOBBY_MODULE_HOST, 'Lobby members read from the client module')
    return {sessionClients=sessionClients[lobby] or {}}
end
LUI.UITimer={newElementTimer=function(interval, once, callback)
    local timer=element(); timer.interval=interval; timer.once=once; timer.callback=callback; return timer end}
CoD.OverlayUtility={ShowToast=function(state, title, text) table.insert(toasts, text) end}
local lobbyMenu=element()
S.attachLobby(lobbyMenu,0)
assert(findText(lobbyMenu,'PRESS [L]  LOADED MODS (2)'), 'Lobby prompt missing')
inputSource(lobbyMenu,0)
assert(hasText(lobbyMenu,'LOADED MODS (2)') and hasImage(lobbyMenu,'ui_button_xenon_stick_ani_32_Rdown'),
    'Lobby prompt did not switch to controller art')
-- Co-op: the lobby polls its host every 3 s and shows a changed status once.
local watcher
for _, child in ipairs(lobbyMenu.children) do if child.callback and child.interval==3000 then watcher=child end end
assert(watcher and watcher.interval==3000 and not watcher.once, 'Lobby host watcher missing')
-- A lobby rebuilt after a match attaches before its container has a height;
-- the menu timer fits the grown row list once the height is known.
local function rowList(rows)
    local list=element(); list.isUIList=true; list.hCount=1; list.vCount=rows; list.height=rows*30
    list.updateLayout=function() end
    list.setVerticalCount=function(self, count) self.vCount=count; self.height=count*30 end
    return list
end
local function column(height, list, header)
    local box=element(); box.boxHeight=height
    local top=element(); top.getHeight=function() return header end
    top.getNextSibling=function() return list end
    list.getHeight=function(self) return self.height end
    list.getNextSibling=function() return nil end
    box.getHeight=function(self) return self.boxHeight end
    box.getFirstChild=function() return top end
    box.selectionList=list
    return box
end
-- A mod's own list keeps the rows it shows without Stack, even when it
-- overflows; only rows Stack's menu composition added are trimmed.
S.menuRowsAdded=nil
local own=element(); local ownList=rowList(10); own.LeftContainer={selectionList=column(346, ownList, 100)}
S.attachLobby(own,0)
assert(ownList.vCount==10, 'Single-mod lobby list trimmed: '..ownList.vCount)
S.menuRowsAdded=1
local one=element(); local oneList=rowList(10); one.LeftContainer={selectionList=column(346, oneList, 100)}
S.attachLobby(one,0)
assert(oneList.vCount==9, 'Lobby list trimmed past the rows Stack added: '..oneList.vCount)
S.menuRowsAdded=3
local returned=element(); local late=rowList(10); local lateBox=column(0, late, 100)
returned.LeftContainer={selectionList=lateBox}
S.attachLobby(returned,0)
assert(late.vCount==10, 'List fitted against an unmeasured container')
local fitter
for _, child in ipairs(returned.children) do if child.callback and child.interval==500 then fitter=child end end
assert(fitter and not fitter.once, 'Lobby list re-fit timer missing')
lateBox.boxHeight=346; fitter.callback()
assert(late.vCount==8 and late.height<=246, 'Returned lobby list not fitted: '..late.vCount)
fitter.callback()
assert(late.vCount==8, 'Fitted lobby list changed again')
local fresh=element(); local now=rowList(10); fresh.LeftContainer={selectionList=column(346, now, 100)}
S.attachLobby(fresh,0)
assert(now.vCount==8, 'Measured lobby list not fitted at attach')
-- A first lobby measured while its container is still short regains rows
-- (never past the native count) once the full height is known.
local first=element(); local short=rowList(10); local shortBox=column(316, short, 100)
first.LeftContainer={selectionList=shortBox}
S.attachLobby(first,0)
assert(short.vCount==7, 'Short lobby list not fitted: '..short.vCount)
local regrow
for _, child in ipairs(first.children) do if child.callback and child.interval==500 then regrow=child end end
shortBox.boxHeight=346; regrow.callback()
assert(short.vCount==8, 'Lobby list did not regain rows: '..short.vCount)
shortBox.boxHeight=2000; regrow.callback()
assert(short.vCount==10, 'Lobby list grew past or short of its native count: '..short.vCount)
lobbyActive={[0]=true}; lobbyHost={[0]=true}; hostXuid='x64:0110000100000002'
watcher.callback()
assert(joinCalls[#joinCalls]=='self:x64:0110000100000002|' and #toasts==0, 'Own party treated as joined: '..joinCalls[#joinCalls])
-- While hosting, the other players are listed (not the host or a local player)
-- and a reported problem with one of them is shown once.
sessionClients={[0]={{xuid='x64:0110000100000002',isHost=true,isLocal=true},
    {xuid='x64:0110000100000003',isHost=false,isLocal=false},{xuid='x64:0110000100000004',isHost=false,isLocal=true},
    {xuid='x64:0110000100000005',isHost=false,isLocal=false}}}
local member={headline='Player not on your stack',text='Friend shows no Workshop Stack status.'}
joinStatus=member
watcher.callback(); watcher.callback()
assert(joinCalls[#joinCalls]=='self:x64:0110000100000002|x64:0110000100000003,x64:0110000100000005' and
    #toasts==1 and toasts[1]==member.headline, 'Lobby players not listed or status not shown once: '..joinCalls[#joinCalls])
assert(findText(S.viewer(0),'Friend shows no Workshop Stack status.'), 'Viewer does not explain a lobby player')
local listing=Engine.LobbyGetSessionClients
Engine.LobbyGetSessionClients=function() error('lobby listing failed') end
joinStatus={headline='',text=''}; watcher.callback()
assert(joinCalls[#joinCalls]=='self:x64:0110000100000002|?', 'A failed member listing not reported: '..joinCalls[#joinCalls])
Engine.LobbyGetSessionClients=listing; sessionClients={}; toasts={}
local versions={headline='Stack version differs',
    text='The host uses Workshop Stack 1.1.4; you have 1.1.5. Both players need the same Workshop Stack version.'}
lobbyHost={[0]=false}; hostXuid='x64:0110000100000003'; joinStatus=versions
watcher.callback(); watcher.callback()
assert(joinCalls[#joinCalls]=='x64:0110000100000003' and #toasts==1 and toasts[1]==versions.headline, 'Join status not shown exactly once')
local explained=S.viewer(0)
assert(findText(explained,'The host uses Workshop Stack 1.1.4; you have 1.1.5.') and
    findText(explained,'Both players need the same Workshop Stack version.'), 'Viewer does not explain the join status')
joinStatus={headline='',text=''}; watcher.callback()
assert(not findText(S.viewer(0),'Both players need the same Workshop Stack version.'), 'Cleared join status still explained')
joinStatus=versions; watcher.callback()
assert(#toasts==2, 'A returning status was not shown again')
lobbyActive={[0]=true,[1]=true}; lobbyHost={[0]=false,[1]=true}; joinStatus={headline='',text=''}
watcher.callback()
assert(string.sub(joinCalls[#joinCalls],1,5)=='self:', 'Hosted game lobby treated as joined')
local lobbyActiveFunction=Engine.IsLobbyActive
Engine.IsLobbyActive=nil
watcher.callback()
assert(joinCalls[#joinCalls]=='?', 'Missing lobby functions not reported')
Engine.IsLobbyActive=lobbyActiveFunction
map='zm_prototype'
local joinCount=#joinCalls
watcher.callback()
map='core_frontend'
assert(#joinCalls==joinCount, 'Lobby host watcher ran inside a match')

-- Turn off. Native code runs this file several times per menu VM; BO3's own
-- constructors survive that. The button and Clear All on an empty draft ask
-- first; a refusal keeps Stack's menus.
assert(loadstring(frontendSource))()
assert(S.stockMenus.MenuModsLoad==stockModsMenu and S.lobbyOriginal==stockLobby, 'Re-running the UI lost the stock menus')
assert(LUI.createMenu.MenuModsLoad~=stockModsMenu and LUI.createMenu.Lobby==S.lobbyWrapper, 'Stack menus not installed')
active={{id='111',title='Alpha'},{id='222',title='Beta'}}; activeSettings=''; activeRanking='v2'
calls={}; closed=nil
local offMenu=S.editor(0)
local offLobby=element()
S.attachLobby(offLobby,0)
assert(findText(offLobby,'LOADED MODS'), 'Lobby prompt missing before turning off')
clickButton(offMenu,'TURN OFF STACK')
assert(#calls==0 and findText(offMenu,'Press TURN OFF STACK again'), 'Turn off did not ask')
rejectApply=true; applyError='BO3 refused to unload the mods.'
clickButton(offMenu,'TURN OFF STACK')
assert(calls[1]=='bo3stack/disable' and findText(offMenu,'BO3 refused to unload') and not S.disabled and
    LUI.createMenu.MenuModsLoad~=stockModsMenu, 'A refused turn off changed the menus')
rejectApply=false; calls={}
offMenu.keys[keys.LUI_KEY_LSTICK_PRESSED](); offMenu.keys[keys.LUI_KEY_LSTICK_PRESSED]()
assert(ids(offMenu.orderList)=='' and #calls==0 and findText(offMenu,'press Clear All again to turn off'), 'Clear did not offer turning off')
offMenu.keys[keys.LUI_KEY_LSTICK_PRESSED]()
assert(#calls==0 and findText(offMenu,'Press Clear All again to turn off Workshop Stack'), 'Clear All on an empty draft did not ask')
-- No mod was active: BO3 keeps this VM, so its own menus come back here.
disableReloads=false
offMenu.keys[keys.LUI_KEY_LSTICK_PRESSED]()
assert(#calls==1 and calls[1]=='bo3stack/disable' and closed==offMenu and S.disabled, 'Turn off did not run or leave the editor')
assert(LUI.createMenu.MenuModsLoad==stockModsMenu and LUI.createMenu.Lobby==stockLobby and LUI.createMenu.BO3StackLoadedMods==nil,
    'Stock menus not restored')
assert(not findText(offLobby,'LOADED MODS'), 'Loaded Mods prompt still shown after turning off')
local watched=#joinCalls
watcher.callback()
assert(#joinCalls==watched, 'Co-op watcher ran while turned off')
local plainLobby=S.lobbyWrapper(0)
assert(plainLobby and not plainLobby.bo3StackPrompt, 'An old lobby wrapper still added the prompt while turned off')
-- A mod was active: BO3 reloads its menus; the editor waits, then leaves.
assert(loadstring(frontendSource))()
assert(not S.disabled and LUI.createMenu.MenuModsLoad~=stockModsMenu and S.stockMenus.MenuModsLoad==stockModsMenu,
    'Turning back on did not reinstall Stack menus over the stock ones')
calls={}; closed=nil; disableReloads=true
offMenu=S.editor(0)
clickButton(offMenu,'TURN OFF STACK'); clickButton(offMenu,'TURN OFF STACK')
assert(calls[1]=='bo3stack/disable' and closed==nil and findText(offMenu,'reloading its menus'), 'Reloading turn off left early')
local fallback
for _, child in ipairs(offMenu.children) do if child.callback and child.interval==1000 then fallback=child end end
for _ = 1, 9 do fallback.callback() end
assert(closed==nil, 'Turn off left before BO3 had time to reload')
fallback.callback()
assert(closed==offMenu, 'Turn off never left the editor without a reload')
assert(loadstring(frontendSource))()

-- All callbacks are inert after a map transition.
local count,presetCount=#calls,#presetCalls
map='zm_prototype'
menu.keys[keys.LUI_KEY_XBY_PSTRIANGLE]()
clickButton(menu,'REMOVE')
assert(S.snapshot()==nil and S.editor(0)==nil and S.viewer(0)==nil and S.presets(0)==nil and S.components(0)==nil and S.presetName(0)==nil,
    'A menu opened inside a match')
assert(#calls==count and #presetCalls==presetCount, 'UI callback modified a running match')
''')
# Executing the installer inside a match must not register any UI at all.
game = LuaRuntime()
game.execute("Engine={GetCurrentMap=function() return 'zm_prototype' end}")
game.execute(source)
assert game.globals().BO3StackUI is None
print('Lua 5.1: editor add/remove/move, pick-up move mode (keyboard/controller/mouse), settings profile, component rankings '
      '(per-group order, pick-up, keep/back confirmation), apply request/no-op/failure, clear/back confirmations, title truncation, '
      'input-device hints with native controller art, presets save/rename/replace/delete/load/missing/write failure, viewer, lobby prompt, turn off (stock menus restored, reload wait), '
      'co-op lobby host watcher and gameplay exclusion passed.')
