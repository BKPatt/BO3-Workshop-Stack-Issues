"""Exercise production menu composition with unrelated provider fixtures."""
from pathlib import Path
from lupa.lua51 import LuaRuntime

root = Path(__file__).resolve().parents[1]
source = (root / 'workshop/ui/bo3stack/frontend.lua').read_text()
production = source[source.index('local function menuCopy'):source.index('function S.boundMenuList')]
lua = LuaRuntime()
lua.execute(r'''
local function stockAction() return 'stock' end
CoD={identity='public',LobbyBase={owner='public'},LobbyButtons={
    START={stringRef='Start',customId='start',action=stockAction,param={targetName='Game'}},
    HIDDEN_STOCK={stringRef='Hidden stock',customId='hidden',action=stockAction}},LobbyMenus={}}
publicCoD=CoD
opened={}
navigated={}
LUI={UIElement={},createMenu={}}
-- The winning mod already registered its own menu under a shared name.
winnerOptions=function() return 'winner options' end
LUI.createMenu.SharedOptions=winnerOptions
function OpenOverlay(menu,name) table.insert(navigated,name);return LUI.createMenu[name] and LUI.createMenu[name]() end
LUI.UIElement.registerEventHandler=function(self,name,callback) self[name]=callback;return 'event',nil end
LUI.UIElement.linkToElementModel=function(self,element,name,subscribe,callback) self.update=callback end
LUI.UIElement.subscribeToModel=function(self,model,callback,immediate) self.subscription=callback;return model,nil end
LUI.UIElement.mergeStateConditions=function(self,entries) self.conditions=entries end
LUI.OverrideFunction_CallOriginalFirst=function(self,name,callback) self[name]=callback end
LUI.OverrideFunction_CallOriginalSecond=LUI.OverrideFunction_CallOriginalFirst
CoD.Menu={AddButtonCallbackFunction=function(self,element,controller,key,shortcut,action,label,disabled)
    element.action,element.label=action,label
    return 'registered',nil
end}
CoD.LobbyMenus.AddButtonsForTarget=function(controller,target)
    return {{optionDisplay='Start',customId='start',action=stockAction,disabled=false,param={targetName='Game'}}}
end
S={frontend=function() return map=='core_frontend' end,
    snapshot=function() return {active=active} end}
map='core_frontend'
active={{id='mod_winner'},{id='mod_alpha'},{id='mod_beta'},{id='mod_gamma'}}
providers={{id='mod_winner',active=true},{id='mod_alpha',active=false},{id='mod_beta',active=false},{id='mod_gamma',active=false}}
displaced={['mod_alpha/ui/shared/options']=true}
diagnostics={}
requests={}
publicRequires={}
function require(path)
    table.insert(requests,path)
    if path=='bo3stack/menu-providers' then BO3StackMenuProviders=providers;return true end
    if string.find(path,'bo3stack/diagnostic/',1,true)==1 then table.insert(diagnostics,path);return true end
    local key=string.match(path,'^bo3stack/menu%-displaced/(.+)$')
    if key then return displaced[key] or false end
    local id,name=string.match(path,'^bo3stack/menu%-source/([^/]+)/(.+)$')
    if not id then table.insert(publicRequires,path);return true end
    assert(id~='mod_winner','The active catalog provider was re-executed')
    local env=BO3StackMenuEnvironments[id]
    local chunk
    if name=='ui/t6/lobby/lobbymenubuttons' then
        if id=='mod_beta' then return false end -- ships no button catalog of its own
        chunk=[[
            -- A partial provider extends an already cached stock catalog.
            assert(CoD.LobbyButtons.START and CoD.LobbyButtons.HIDDEN_STOCK)
            CoD.LobbyButtons.START.disabled=true
            CoD.identity=providerId
            CoD.LobbyBase.owner=providerId
            CoD.LobbyBase.dispatch=function(...) return providerId,nil,select('#',...),... end
        ]]
    elseif name=='ui/shared/options' then
        chunk=[[
            -- Displaced by the winner's bundled copy: runs privately.
            CoD.SharedOptionsWidget={owner=providerId}
            LUI.createMenu.SharedOptions=function() return providerId..' options' end
            LUI.createMenu.UniqueOptions=function() return providerId..' unique' end
        ]]
    elseif name=='ui/t6/lobby/lobbymenus' then
        chunk=[[
            require('ui.T6.lobby.lobbymenubuttons')
            require('ui.shared.options')
            require('ui.unique.module')
            if rawget(CoD,'identity')==nil then CoD.identity=providerId end
            if rawget(CoD.LobbyBase,'dispatch')==nil then CoD.LobbyBase.dispatch=function(...) return providerId,nil,select('#',...),... end end
            CoD.LobbyMenus={}
            CoD.LobbyMenus.AddButtonsForTarget=function(controller,target)
                if providerId=='mod_gamma' then error('incompatible target') end
                if target=='guest' then return {} end
                return {
                    {optionDisplay='Start',customId='start',param={targetName='Game'},action=function() error('duplicate stock') end},
                    {optionDisplay='Hidden stock',customId='hidden',action=function() error('hidden stock restored') end},
                    {optionDisplay=providerId..' settings',customId='settings',param='same',
                        action=function(...) return globalDispatch(...) end,disabled=target=='disabled'},
                    {optionDisplay='Shared settings',customId='shared',action=function() return providerId end},
                    {optionDisplay=providerId..' options',customId='options',param={targetName='SharedOptions'},
                        action=function(self) return OpenOverlay(self,'SharedOptions') end},
                    {optionDisplay='Throw',customId=providerId..'_throw',action=function() error('callback failure') end}
                }
            end
        ]]
    else error('Unexpected source '..path) end
    env.providerId=id
    setfenv(assert(loadstring(chunk)),env)()
    return true
end
function globalDispatch(...)
    CoD.createdMenuState={opened=true,owner=CoD.identity}
    local element=setmetatable({}, {__index=LUI.UIElement})
    local function later(...) return CoD.createdMenuState.owner,CoD.LateModule.value,select('#',...),... end
    element:registerEventHandler('event',later)
    element:linkToElementModel(element,'value',true,later)
    element:subscribeToModel('model',later,false)
    element:mergeStateConditions({{stateName='visible',condition=later}})
    CoD.Menu.AddButtonCallbackFunction({},element,0,1,'key',later,later,false)
    LUI.OverrideFunction_CallOriginalFirst(element,'close',later)
    opened[CoD.identity]=element
    return CoD.identity,CoD.LobbyBase.dispatch(...)
end
''')
lua.execute(production)
lua.execute(r'''
S.installMenuContributions()
assert(CoD==publicCoD and CoD.LobbyBase.owner=='public','Provider startup overwrote public context')
assert(not CoD.LobbyButtons.START.disabled,'Partial provider mutated a public button descriptor')
assert(not BO3StackMenuEnvironments.mod_winner,'The active catalog provider got a private copy')
-- Displaced modules ran privately; unique ones used the ordinary loader.
local uniques=0
for _,path in ipairs(publicRequires) do if path=='ui.unique.module' then uniques=uniques+1 end end
assert(uniques==3,'Non-displaced module did not use the public loader')
assert(CoD.SharedOptionsWidget==nil and BO3StackMenuEnvironments.mod_alpha.CoD.SharedOptionsWidget.owner=='mod_alpha',
    'Displaced module definitions leaked into the public CoD')
-- Colliding menu names get a private alias; new names stay public.
assert(LUI.createMenu.SharedOptions==winnerOptions,'Provider replaced the winning menu')
assert(LUI.createMenu.BO3Stack_mod_alpha_SharedOptions()=='mod_alpha options','Colliding provider menu not aliased')
assert(LUI.createMenu.UniqueOptions()=='mod_alpha unique','Unique provider menu not published')
local composed=CoD.LobbyMenus.AddButtonsForTarget
S.installMenuContributions()
assert(composed==CoD.LobbyMenus.AddButtonsForTarget,'Repeated installation stacked wrappers')
local rows=composed(0,'host')
-- start + alpha(settings, shared, options, throw) + beta(settings, options, throw)
assert(#rows==8,'Missing entries, duplicate common entry, or restored hidden stock row: '..#rows)
assert(rows[2].optionDisplay=='mod_alpha settings' and rows[6].optionDisplay=='mod_beta settings','Provider order changed')
assert(rows[3].action()=='mod_alpha','Shared menu entry lost first-provider precedence')
-- Navigation from a provider row reaches that provider's own menu.
assert(rows[4].param.targetName=='BO3Stack_mod_alpha_SharedOptions','Row navigation target not aliased')
assert(rows[4].action({})=='mod_alpha options' and navigated[#navigated]=='BO3Stack_mod_alpha_SharedOptions',
    'Provider navigation opened the winning menu')
assert(rows[7].param.targetName=='SharedOptions' and rows[7].action({})=='winner options',
    'A provider without its own copy lost the public menu')
local identity,a,b,n,c,d=rows[6].action('input',nil)
assert(identity=='mod_beta' and a=='mod_beta' and b==nil and n==2 and c=='input' and d==nil,'Callback environment/arguments/results lost')
assert(CoD==publicCoD and CoD.LobbyBase.owner=='public','Callback context leaked')
assert(BO3StackMenuEnvironments.mod_beta.CoD.createdMenuState.opened,'Menu constructor state was stranded in the temporary callback context')
-- Engine callbacks execute after the top-level opening action has returned.
CoD.LateModule={value=11}
rows[2].action()
assert(CoD.createdMenuState==nil,'Provider constructor state escaped to another provider')
for _,owner in ipairs({'mod_alpha','mod_beta'}) do
    local element=opened[owner]
    for _,callback in ipairs({element.event,element.update,element.subscription,element.conditions[1].condition,element.action,element.label,element.close}) do
        local identity,late,n,a,b=callback('deferred',nil)
        assert(identity==owner and late==11 and n==2 and a=='deferred' and b==nil,'Deferred callback lost its provider, late modules or nil arguments')
        assert(CoD==publicCoD and S.menuCallbackContext.active==nil,'Deferred callback context leaked')
    end
end
local unowned=setmetatable({}, {__index=LUI.UIElement})
local unownedAction=function() return CoD.identity end
unowned:registerEventHandler('event',unownedAction)
assert(unowned.event==unownedAction and unowned.event()=='public','Unowned callback was changed')
local ok=pcall(rows[5].action)
assert(not ok and CoD==publicCoD,'Throwing callback retained provider globals')
assert(#diagnostics==1,'Provider failure not diagnosed once')
composed(0,'host');assert(#diagnostics==1,'Provider errors flooded diagnostics')
assert(#composed(0,'guest')==1,'Provider host visibility rule was bypassed')
assert(composed(0,'disabled')[2].disabled,'Disabled rule was discarded')
active={{id='mod_beta'},{id='mod_alpha'}}
local reverse=composed(0,'host')
assert(reverse[2].bo3StackProvider=='mod_beta' and reverse[3].action()=='mod_beta','Reordered selection used stale provider priority')
active={};assert(#composed(0,'host')==1,'Unloaded provider still contributes')
active={{id='mod_alpha'}};map='zm_castle'
assert(#composed(0,'host')==1,'Frontend menu composition leaked into gameplay')
''')
# A failing displaced module is reported and the provider is skipped, also
# when a mod replaced error() with a function that only prints (AAE).
for quiet_error in (False, True):
    fail = LuaRuntime()
    if quiet_error: fail.execute('error=function(message) end')
    fail.execute(r'''
CoD={LobbyBase={},LobbyButtons={},LobbyMenus={AddButtonsForTarget=function() return {{customId='start',action=function() end}} end},Menu={}}
LUI={UIElement={},createMenu={}}
S={frontend=function() return true end,snapshot=function() return {active={{id='w'},{id='x'}}} end}
diagnostics={}
function require(path)
    if path=='bo3stack/menu-providers' then BO3StackMenuProviders={{id='w',active=true},{id='x',active=false}};return true end
    if string.find(path,'bo3stack/diagnostic/',1,true)==1 then table.insert(diagnostics,path);return true end
    if path=='bo3stack/menu-displaced/x/ui/broken' then return true end
    if path=='bo3stack/menu-source/x/ui/broken' then return false end
    if path=='bo3stack/menu-source/x/ui/t6/lobby/lobbymenus' then
        setfenv(assert(loadstring("require('ui.broken')")),BO3StackMenuEnvironments.x)();return true
    end
    return false
end
''')
    fail.execute(production)
    fail.execute(r'''
local before=CoD.LobbyMenus.AddButtonsForTarget
S.installMenuContributions()
assert(CoD.LobbyMenus.AddButtonsForTarget==before,'Failed provider still composed')
assert(#diagnostics==1 and string.find(diagnostics[1],'Could not initialize ui/broken',1,true),'Failure not diagnosed')
''')
# A provider's button wrapper requires its own base catalog through the public
# loader. Whether that base replaces or edits CoD.LobbyButtons, the change
# stays with the provider and the winning catalog keeps its buttons.
for mode in ('replace', 'edit'):
    base = LuaRuntime()
    base.execute(r'''
    local function winnerAction() return 'winner' end
    winnerButtons={CUSTOM={stringRef='Custom games',customId='custom',action=winnerAction},
        SHARED={stringRef='Winner shared',customId='shared',action=winnerAction}}
    CoD={LobbyBase={},LobbyButtons=winnerButtons,Menu={},LobbyMenus={AddButtonsForTarget=function()
        return {{customId='custom',action=CoD.LobbyButtons.CUSTOM.action}}
    end}}
    publicCoD=CoD
    LUI={UIElement={},createMenu={}}
    S={frontend=function() return true end,snapshot=function() return {active={{id='w'},{id='p'},{id='q'}}} end}
    notes={}
    baseRuns=0
    function require(path)
        if path=='bo3stack/menu-providers' then
            BO3StackMenuProviders={{id='w',active=true},{id='p',active=false},{id='q',active=false}};return true
        end
        if string.find(path,'bo3stack/note/',1,true)==1 then table.insert(notes,path);return true end
        if string.find(path,'bo3stack/menu%-displaced/')==1 then return false end
        if path=='ui.t6.lobby.lobbymenubuttons_og' then
            -- Runs once, in the public environment, like the engine loader.
            baseRuns=baseRuns+1
            if baseRuns>1 then return true end
            if mode=='replace' then
                CoD.LobbyButtons={START={stringRef='Stock start',customId='start',action=function() return 'stock' end}}
            else
                CoD.LobbyButtons.START={stringRef='Stock start',customId='start',action=function() return 'stock' end}
                CoD.LobbyButtons.CUSTOM=nil
            end
            return true
        end
        local id,name=string.match(path,'^bo3stack/menu%-source/([^/]+)/(.+)$')
        if not id then return true end
        local env=BO3StackMenuEnvironments[id]
        local chunk
        if name=='ui/t6/lobby/lobbymenubuttons' then
            chunk=[[
                require('ui.t6.lobby.lobbymenubuttons_og')
                CoD.LobbyButtons.START.stringRef=providerId..' start'
            ]]
        else
            chunk=[[
                require('ui.t6.lobby.lobbymenubuttons')
                CoD.LobbyMenus.AddButtonsForTarget=function()
                    return {{optionDisplay='Provider start',customId='pstart',action=CoD.LobbyButtons.START.action}}
                end
            ]]
        end
        env.providerId=id
        setfenv(assert(loadstring(chunk)),env)()
        return true
    end
    ''')
    base.globals().mode = mode
    base.execute(production)
    base.execute(r'''
    S.installMenuContributions()
    assert(CoD.LobbyButtons==winnerButtons,'Public button catalog replaced by a provider base module')
    assert(CoD.LobbyButtons.CUSTOM and CoD.LobbyButtons.START==nil,'Public button catalog edited by a provider base module')
    assert(baseRuns==2,'Base module not shared by both providers')
    for _,id in ipairs({'p','q'}) do
        local private=BO3StackMenuEnvironments[id].CoD.LobbyButtons
        assert(private.START and private.START.stringRef==id..' start','Provider lost its own base catalog: '..id)
        if mode=='replace' then assert(private.CUSTOM==nil,'Replaced provider catalog kept winner buttons') end
    end
    assert(BO3StackMenuEnvironments.p.CoD.LobbyButtons.START~=BO3StackMenuEnvironments.q.CoD.LobbyButtons.START,
        'Providers share one base descriptor')
    assert(#notes==1 and string.find(notes[1],'module=ui/t6/lobby/lobbymenubuttons_og kept private: LobbyButtons',1,true),'Kept change not noted')
    local rows=CoD.LobbyMenus.AddButtonsForTarget(0,'host')
    assert(#rows==2 and rows[1].action()=='winner','Winning catalog rows broken')
    ''')

# The engine linked one provider's menu builder while another provider's
# button catalog won (Spiritual Invasion above All-around Enhancement). The
# builder reads a button only its own catalog defines: the public catalog
# gains that button, keeps the winning versions of shared buttons, and the
# builder's provider is not run a second time as a contributor.
owner = LuaRuntime()
owner.execute(r'''
local function spiritAction() return 'spirit' end
CoD={LobbyBase={},Menu={},LobbyMenus={},LobbyButtons={
    START={stringRef='Start',customId='start',action=spiritAction},
    SHARED={stringRef='Spirit shared',customId='shared',action=spiritAction}}}
publicCoD=CoD
-- The linked builder, as the engine loaded it: it indexes its own button.
CoD.LobbyMenus.AddButtonsForTarget=function()
    return {{customId='start',action=CoD.LobbyButtons.START.action},
        {customId=CoD.LobbyButtons.OWN_ONLY.customId,action=CoD.LobbyButtons.OWN_ONLY.action},
        {customId='shared',action=CoD.LobbyButtons.SHARED.action}}
end
LUI={UIElement={},createMenu={}}
S={frontend=function() return true end,snapshot=function() return {active={{id='s'},{id='a'}}} end}
notes={}
function require(path)
    if path=='bo3stack/menu-providers' then
        BO3StackMenuProviders={{id='s',active=true,menus=false},{id='a',active=false,menus=true}};return true
    end
    if string.find(path,'bo3stack/note/',1,true)==1 then table.insert(notes,path);return true end
    if string.find(path,'bo3stack/diagnostic/',1,true)==1 then error(path) end
    if string.find(path,'bo3stack/menu%-displaced/')==1 then return false end
    local id,name=string.match(path,'^bo3stack/menu%-source/([^/]+)/(.+)$')
    if not id then return true end
    assert(id=='a','Winning catalog provider re-executed')
    local chunk
    if name=='ui/t6/lobby/lobbymenubuttons' then
        chunk=[[
            CoD.LobbyButtons.OWN_ONLY={stringRef='Own only',customId='own',action=function() return 'own' end}
            CoD.LobbyButtons.SHARED={stringRef='Own shared',customId='shared',action=function() return 'own shared' end}
        ]]
    else
        chunk=[[
            require('ui.t6.lobby.lobbymenubuttons')
            CoD.LobbyMenus.AddButtonsForTarget=function()
                return {{customId='own',action=CoD.LobbyButtons.OWN_ONLY.action},{customId='extra',action=function() end}}
            end
        ]]
    end
    setfenv(assert(loadstring(chunk)),BO3StackMenuEnvironments[id])()
    return true
end
''')
owner.execute(production)
owner.execute(r'''
S.installMenuContributions()
assert(CoD.LobbyButtons.OWN_ONLY and CoD.LobbyButtons.OWN_ONLY.action()=='own','Owner button not added')
assert(CoD.LobbyButtons.SHARED.stringRef=='Spirit shared','Winning catalog lost a shared button')
local rows=CoD.LobbyMenus.AddButtonsForTarget(0,'host')
assert(#rows==3,'Owner rows composed twice or missing: '..#rows)
assert(rows[2].action()=='own' and rows[3].action()=='spirit','Owner rows wrong')
assert(#notes==1 and string.find(notes[1],'Menu provider=a buttons added to the winning catalog: 1',1,true),'Fill not noted')
S.installMenuContributions()
assert(#notes==1,'Fill repeated after composition was installed')
''')

print('Production menu composition: active-catalog skip, private displaced modules, menu-name aliasing and aliased navigation, '
      'independent providers, private base catalogs, duplicate rules, host/disabled gates, callback ownership, errors, reorder/unload, '
      'gameplay exclusion and linked-builder button fill passed')
