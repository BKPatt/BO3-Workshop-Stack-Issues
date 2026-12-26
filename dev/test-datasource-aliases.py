"""Replacement list data sources run other providers' extensions of the stock
source (lua_datasource_aliases.hpp), on Lua 5.1 (lupa)."""
import re
from pathlib import Path
from lupa.lua51 import LuaRuntime

src = (Path(__file__).resolve().parents[1] / 'native' / 'src' / 'lua_datasource_aliases.hpp').read_text(encoding='utf-8')
runtime = re.search(r'runtime_source=R"lua\((.*?)\)lua"', src, re.S).group(1)

L = LuaRuntime()
L.execute('''
-- Stock ListHelper: items under the source's name, recorded on the list.
function ListHelper_SetupDataSource(name, items)
    return {prepare = function(controller, list, filter)
        list[name] = items(controller)
        list.customDataSourceHelper = name
    end}
end
DataSources = {}
DataSources.StartMenuGameOptions = ListHelper_SetupDataSource("StartMenuGameOptions", function()
    return {{text = "RESUME"}, {text = "END GAME"}}
end)
''')
L.execute(runtime)
L.execute(runtime)  # installing twice keeps the first table
L.execute('A = BO3StackDataSourceAlias')
assert L.eval('A.base("StartMenuGameOptions")') is True
assert L.eval('A.base("StartMenuGameOptions")') is False, 'the base goes in once'
assert L.eval('A.base("Missing")') is False

# Another provider extends the stock source after the base (ZShare's shape).
L.execute('''
local prepare = DataSources.StartMenuGameOptions.prepare
DataSources.StartMenuGameOptions.prepare = function(controller, list, filter)
    prepare(controller, list, filter)
    local items = list[list.customDataSourceHelper]
    table.insert(items, #items, {text = "ZSHARE SETTINGS"})
end
function texts(list)
    local out = {}
    for _, item in ipairs(list[list.customDataSourceHelper]) do out[#out + 1] = item.text end
    return table.concat(out, ",")
end
stock = {}
DataSources.StartMenuGameOptions.prepare(0, stock)
''')
assert L.eval('texts(stock)') == 'RESUME,ZSHARE SETTINGS,END GAME', 'the stock list is unchanged'

# The replacement widget's own source, linked to the stock one.
L.execute('''
DataSources.ModStartMenuGameOptions = ListHelper_SetupDataSource("ModStartMenuGameOptions", function()
    return {{text = "RESUME"}, {text = "CHARACTER"}, {text = "END GAME"}}
end)
''')
assert L.eval('A.link("StartMenuGameOptions", "ModStartMenuGameOptions")') is True
assert L.eval('A.link("StartMenuGameOptions", "ModStartMenuGameOptions")') is False, 'linked once'
L.execute('mod = {} DataSources.ModStartMenuGameOptions.prepare(0, mod)')
assert L.eval('mod.customDataSourceHelper') == 'ModStartMenuGameOptions'
assert L.eval('texts(mod)') == 'RESUME,CHARACTER,ZSHARE SETTINGS,END GAME', L.eval('texts(mod)')
assert L.eval('mod.StartMenuGameOptions') is None, 'the stock base did not run on the replacement list'
L.execute('again = {} DataSources.StartMenuGameOptions.prepare(0, again)')
assert L.eval('texts(again)') == 'RESUME,ZSHARE SETTINGS,END GAME', 'the stock list stays stock afterwards'

# A failing extension: the replacement's own list, and the failure is kept.
L.execute('''
local prepare = DataSources.StartMenuGameOptions.prepare
DataSources.StartMenuGameOptions.prepare = function(controller, list, filter)
    prepare(controller, list, filter)
    error("extension failure")
end
broken = {} DataSources.ModStartMenuGameOptions.prepare(0, broken)
''')
assert L.eval('texts(broken)') == 'RESUME,CHARACTER,END GAME', L.eval('texts(broken)')
assert 'extension failure' in L.eval('DataSources.ModStartMenuGameOptions.bo3stackFailed')
assert L.eval('DataSources.StartMenuGameOptions.bo3stackInner') is None, 'the base is released after a failure'

# An extension that replaces the list without the base: the replacement's own.
L.execute('''
DataSources.Other = ListHelper_SetupDataSource("Other", function() return {{text = "STOCK"}} end)
A.base("Other")
DataSources.Other.prepare = function(controller, list) list.Other = {{text = "MINE"}} list.customDataSourceHelper = "Other" end
DataSources.OtherMod = ListHelper_SetupDataSource("OtherMod", function() return {{text = "MOD"}} end)
A.link("Other", "OtherMod")
other = {} DataSources.OtherMod.prepare(0, other)
''')
assert L.eval('texts(other)') == 'MOD', L.eval('texts(other)')

# No extension at all: only the replacement's own prepare runs.
L.execute('''
DataSources.Plain = ListHelper_SetupDataSource("Plain", function() return {{text = "STOCK"}} end)
A.base("Plain")
DataSources.PlainMod = ListHelper_SetupDataSource("PlainMod", function() return {{text = "MOD"}} end)
A.link("Plain", "PlainMod")
plain = {} DataSources.PlainMod.prepare(0, plain)
''')
assert L.eval('texts(plain)') == 'MOD'

# A stock source without the base is not linked.
L.execute('''
DataSources.Late = ListHelper_SetupDataSource("Late", function() return {} end)
DataSources.LateMod = ListHelper_SetupDataSource("LateMod", function() return {{text = "MOD"}} end)
''')
assert L.eval('A.link("Late", "LateMod")') is False
assert L.eval('DataSources.LateMod.bo3stackAlias') is False
print('datasource alias Lua ok')
