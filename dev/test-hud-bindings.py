"""Run the production HUD binding Lua (hud_widget_bindings.hpp) against a small fixture."""
import re
from pathlib import Path
from lupa.lua51 import LuaRuntime

root = Path(__file__).resolve().parents[1]
header = (root / 'native/src/hud_widget_bindings.hpp').read_text()


def source(name):
    return re.search(r'inline constexpr std::string_view ' + name + r'=R"lua\((.*?)\)lua";', header, re.S).group(1)


for quiet_error in (False, True):
    lua = LuaRuntime()
    if quiet_error:
        # AAE replaces error() with a function that only prints.
        lua.execute('error=function(message) end')
    lua.execute(r'''
publicRow={}; boundRow={}; publicList={}; boundList={}
CoD={Row=publicRow}; DataSources={List=publicList}
seen={}
LUI={createMenu={Old=function() return 'old' end}}
''')
    lua.execute(source('begin_source'))
    lua.execute(source('environment_source'))
    lua.execute(r'''
local e=BO3StackHudBindRequest.environment
e.CoD.Row=boundRow; e.DataSources.List=boundList
LUI.createMenu.Hud=function(controller, fail)
    seen.row, seen.list=CoD.Row, DataSources.List
    if fail then local broken=nil; return broken.field end
    return 'menu', controller
end
''')
    lua.execute(source('wrap_source'))
    lua.execute(r'''
local s=BO3StackHudBindRequest
assert(s.wrapped==1 and s.classes==2, 'Bound entries or menus not counted')
assert(LUI.createMenu.Old() == 'old', 'Menu defined before the module was wrapped')
local menu, controller=LUI.createMenu.Hud(3)
assert(menu=='menu' and controller==3, 'Constructor results changed')
assert(seen.row==boundRow and seen.list==boundList, 'Bound class or data source not used while building')
assert(CoD.Row==publicRow and DataSources.List==publicList, 'Public entries not restored')
local ok, reason=pcall(LUI.createMenu.Hud, 0, true)
assert(not ok and string.find(tostring(reason), 'broken', 1, true), 'Construction failure not rethrown')
assert(CoD.Row==publicRow and DataSources.List==publicList, 'Public entries not restored after a failure')
''')
    lua.execute(source('finish_source'))
    assert lua.eval('BO3StackHudBindRequest') is None

mark_body = re.search(r'inline std::string mark_source.*?R"lua\((.*?)\)lua"\)\+std::string\(key\)\+"\]=k\\nend\\n";', header, re.S).group(1)
attribute_body = re.search(r'inline std::string attribute_source.*?R"lua\((.*?)\)lua";', header, re.S).group(1)


def mark(key):
    return mark_body + '"' + key + '"]=k\nend\n'


def attribute(key, origin):
    return 'local key="' + key + '"\nlocal origin="' + origin + '"\n' + attribute_body


def nested(lua, key, origin, define):
    # A module the HUD module requires: marked before, attributed after.
    lua.execute(mark(key))
    lua.execute(define)
    lua.execute(attribute(key, origin))


# A copied stock require list (ZTweaks' hud_zm_require): every menu comes from
# modules it requires, one of them another provider's HUD. Nothing is wrapped.
lua = LuaRuntime()
lua.execute('CoD={Row={}}; DataSources={}; LUI={createMenu={}}')
lua.execute(source('begin_source'))
nested(lua, 'ui/uieditor/menus/hud/t7hud_zm', 'foreign', 'Foreign=function() return CoD.Row end; LUI.createMenu.T7Hud_zm=Foreign')
nested(lua, 'ui/uieditor/menus/hud/stockmenu', 'stock', 'LUI.createMenu.StockMenu=function() return CoD.Row end')
lua.execute(source('environment_source'))
lua.execute('BO3StackHudBindRequest.environment.CoD.Row={}')
lua.execute(source('wrap_source'))
lua.execute(r'''
local s=BO3StackHudBindRequest
assert(s.wrapped==0 and s.foreign==1, 'A require list without menus of its own wrapped menus')
assert(LUI.createMenu.T7Hud_zm==Foreign, 'Another provider HUD menu replaced')
''')
lua.execute(source('finish_source'))

# A provider's own HUD: its menu and the stock menus of its tree are wrapped,
# a menu another provider's module defined is not. The innermost module that
# defined a menu owns it (a foreign module requiring a stock one).
lua = LuaRuntime()
lua.execute('publicRow={}; boundRow={}; CoD={Row=publicRow}; DataSources={}; LUI={createMenu={}}')
lua.execute(source('begin_source'))
lua.execute(mark('ui/uieditor/menus/hud/foreign'))
nested(lua, 'ui/uieditor/menus/hud/inner', 'stock', 'LUI.createMenu.Inner=function() return CoD.Row end')
lua.execute('Foreign=function() return CoD.Row end; LUI.createMenu.Foreign=Foreign')
lua.execute(attribute('ui/uieditor/menus/hud/foreign', 'foreign'))
lua.execute('LUI.createMenu.Own=function() return CoD.Row end')
lua.execute(source('environment_source'))
lua.execute('BO3StackHudBindRequest.environment.CoD.Row=boundRow')
lua.execute(source('wrap_source'))
lua.execute(r'''
local s=BO3StackHudBindRequest
assert(s.wrapped==2 and s.foreign==1, 'Own and stock menus not wrapped, or the foreign one wrapped')
assert(LUI.createMenu.Own()==boundRow and LUI.createMenu.Inner()==boundRow, 'Own or stock menu not built with bound classes')
assert(LUI.createMenu.Foreign==Foreign and Foreign()==publicRow, 'Foreign menu built with bound classes')
assert(s.marks['ui/uieditor/menus/hud/foreign']==nil, 'Mark kept after attribution')
''')
lua.execute(source('finish_source'))

print('HUD bindings: bound classes and data sources while building, results, restore and rethrow (also with a non-throwing error()), '
      'foreign menus kept public and require lists without menus not wrapped passed.')
