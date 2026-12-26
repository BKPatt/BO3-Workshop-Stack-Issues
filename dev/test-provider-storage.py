"""Scoped Engine for per-mod loadout saves (provider_storage.hpp), on Lua 5.1 (lupa)."""
import re
from pathlib import Path
from lupa.lua51 import LuaRuntime

src = (Path(__file__).resolve().parents[1] / 'native' / 'src' / 'provider_storage.hpp').read_text(encoding='utf-8')
engine = re.search(r'engine_source=R"lua\((.*?)\)lua"', src, re.S).group(1)
environment = re.search(r'environment_source=R"lua\((.*?)\)lua"', src, re.S).group(1)

L = LuaRuntime()
L.execute('''
calls = {}
local function note(text) calls[#calls + 1] = text end
function require(name) note(name) return true end
Engine = {
    SetClassItem = function(c, class, slot, value) note("set " .. slot .. "=" .. value) return "set-ok" end,
    GetClassItem = function(c, class, slot) note("get " .. slot) return 7, "second" end,
    StorageGetBuffer = function(c, kind) note("buffer") return {root = true} end,
    StorageWrite = function(c, kind) note("write") return true end,
    SetBubbleGumBuff = function() error("engine failure") end,
    Exec = function(c, command) note("exec " .. command) end,
    Localize = function(text) return "L:" .. text end,
}
''')
L.execute(engine)
L.execute(engine)  # installing twice keeps the first factory
L.execute('''
factory = BO3StackStorageEngine
scoped = BO3StackStorageEngine("tf")
''')
assert L.eval('scoped.Localize == Engine.Localize'), 'non-storage functions are the real ones'
assert L.eval('scoped.SetClassItem == scoped.SetClassItem'), 'wrappers are cached'
assert L.eval('scoped.SetClassItem ~= Engine.SetClassItem'), 'storage functions are wrapped'

def run(code):
    L.execute('calls = {}')
    result = L.execute(code)
    return list(L.eval('calls').values()), result

got, _ = run('r1, r2 = scoped.GetClassItem(0, 1, "primary")')
assert got == ['bo3stack/storage/begin/tf', 'get primary', 'bo3stack/storage/end'], got
assert L.eval('r1') == 7 and L.eval('r2') == 'second', 'all results are returned'

got, _ = run('scoped.StorageWrite(1, 20)')
assert got == ['bo3stack/storage/begin/tf', 'write', 'bo3stack/storage/end', 'bo3stack/storage/save/1/tf'], got

got, _ = run('scoped.Exec(0, "  SaveLoadout")')
assert got == ['exec   SaveLoadout', 'bo3stack/storage/save/0/tf'], got
got, _ = run('scoped.Exec(0, "set foo 1")')
assert got == ['exec set foo 1'], got

got, _ = run('ok, message = pcall(scoped.SetBubbleGumBuff, 0, 1, 2, 3)')
assert got == ['bo3stack/storage/begin/tf', 'bo3stack/storage/end'], 'a failing call still closes its scope'
assert not L.eval('ok') and 'engine failure' in L.eval('message'), 'the failure is re-raised'

# A replaced Engine function is wrapped afresh.
L.execute('Engine.StorageGetBuffer = function() calls[#calls + 1] = "patched" return 1 end')
got, _ = run('scoped.StorageGetBuffer(0, 20)')
assert got == ['bo3stack/storage/begin/tf', 'patched', 'bo3stack/storage/end'], got
# Writes through the scoped table reach the real Engine.
L.execute('scoped.Custom = 5')
assert L.eval('Engine.Custom') == 5

# Module environment: scoped Engine, globals and assignments shared with _G.
L.execute('BO3StackStorageScopeRequest = {provider = "zs", key = "ScopeA"}')
L.execute(environment)
assert L.eval('BO3StackStorageScopeRequest') is None
L.execute('''
local chunk = loadstring("Shared = Engine.Localize('x') function DefinedHere() return Engine.GetClassItem(0, 0, 'a') end")
setfenv(chunk, ScopeA)
chunk()
''')
assert L.eval('Shared') == 'L:x', 'globals resolve through the environment and assignments reach _G'
got, _ = run('DefinedHere()')
assert got == ['bo3stack/storage/begin/zs', 'get a', 'bo3stack/storage/end'], got

# Nested under another scope's environment (an objective scope).
L.execute('''
ObjectiveEnv = setmetatable({Engine = setmetatable({GetObjectiveName = function() return nil end}, {__index = Engine})},
    {__index = _G, __newindex = _G})
BO3StackStorageScopeRequest = {provider = "cw", key = "ScopeB", parent = "ObjectiveEnv"}
''')
L.execute(environment)
assert L.eval('ScopeB.Engine.GetObjectiveName() == nil'), 'the parent scope Engine stays underneath'
got, _ = run('ScopeB.Engine.SetClassItem(0, 0, "b", 1)')
assert got == ['bo3stack/storage/begin/cw', 'set b=1', 'bo3stack/storage/end'], got

# GitHub #26: stock codbase, run scoped, installs Engine's missing-function
# handler with setmetatable(Engine, ...). It must reach the real Engine and
# leave the scoped table forwarding, so later Engine calls still work.
L.execute('Engine.DvarInt = function(c, name) return 3 end')
L.execute('BO3StackStorageScopeRequest = {provider = "gfl", key = "ScopeC"}')
L.execute(environment)
L.execute('''
local chunk = loadstring([[
    CoD = CoD or {}
    CoD.NullFunction = function() end
    local handler = {__index = function(_, name) return CoD.NullFunction end}
    if Engine ~= nil then setmetatable(Engine, handler) end
    HighestDLC = Engine.DvarInt(nil, "tu9_highestAvailableDLC")
    Missing = Engine.NoSuchFunction
    HandlerKept = getmetatable(Engine) == handler
    RawDvar = rawget(Engine, "DvarInt")
    rawset(Engine, "RawAdded", 9)
    for name in pairs(Engine) do if name == "DvarInt" then Listed = true end end
    function LaterClassItem() return Engine.GetClassItem(0, 0, "c") end
]])
setfenv(chunk, ScopeC)
chunk()
''')
assert L.eval('HighestDLC') == 3, 'Engine calls work after the module set its metatable'
assert L.eval('Missing == CoD.NullFunction'), 'the handler serves missing members, as on the real Engine'
assert L.eval('HandlerKept and getmetatable(Engine) ~= nil'), 'the handler was installed on the real Engine'
assert L.eval('RawDvar == Engine.DvarInt') and L.eval('rawget(Engine, "RawAdded")') == 9, 'raw access reaches the real Engine'
assert L.eval('Listed'), 'iteration lists the real Engine'
got, _ = run('LaterClassItem()')
assert got == ['bo3stack/storage/begin/gfl', 'get c', 'bo3stack/storage/end'], 'storage calls stay scoped'
L.execute('setmetatable(Engine, nil)')
# Other tables keep the ordinary functions' behavior.
assert L.eval('ScopeC.getmetatable(setmetatable({}, {x = 1})).x') == 1
assert L.eval('ScopeC.rawget({a = 2}, "a")') == 2
print('provider storage Lua ok')
