"""Pause-list merges (lua_datasource_aliases.hpp merge_source) on Lua 5.1
(lupa): donor modules of a replaced widget (M.adopt/M.merge) and a source
one provider defines over another provider's source (M.provider)."""
import re
from pathlib import Path
from lupa.lua51 import LuaRuntime

src = (Path(__file__).resolve().parents[1] / 'native' / 'src' / 'lua_datasource_aliases.hpp').read_text(encoding='utf-8')
merge = re.search(r'merge_source=R"lua\((.*?)\)lua"', src, re.S).group(1)
donor_environment = re.search(r'donor_environment_source=R"lua\((.*?)\)lua"', src, re.S).group(1)


def runtime():
    L = LuaRuntime()
    L.execute('''
    function RestartGame() end
    function QuitGame_MP() end
    function ListHelper_SetupDataSource(name, items)
        return {prepare = function(controller, list) list.rows = items(controller) end}
    end
    DataSources = {}
    function row(text, action) return {models = {displayText = text, action = action}} end
    function texts(name)
        local list = {}
        DataSources[name].prepare(0, list)
        local out = {}
        for _, r in ipairs(list.rows) do out[#out + 1] = r.models.displayText end
        return table.concat(out, ",")
    end
    ''')
    L.execute(merge)
    L.execute(merge)  # installing twice keeps the first table
    assert L.eval('BO3StackListMerge.track()') is True
    assert L.eval('BO3StackListMerge.track()') is True, 'tracking wraps once'
    return L


# Stock definitions (no provider) replace each other as before.
L = runtime()
L.execute('''
DataSources.StartMenuGameOptions = ListHelper_SetupDataSource("StartMenuGameOptions", function()
    return {row("RESUME"), row("RESTART", RestartGame), row("END GAME", QuitGame_MP)}
end)
DataSources.StartMenuGameOptions = ListHelper_SetupDataSource("StartMenuGameOptions", function()
    return {row("RESUME"), row("END GAME", QuitGame_MP)}
end)
''')
assert L.eval('texts("StartMenuGameOptions")') == 'RESUME,END GAME'
assert L.eval('BO3StackListMerge.overlaid') is None

# Weaponry Overhaul's game options, then Killfeed's copy of the stock list:
# Killfeed wins the name, Weaponry's rows join ahead of restart/end.
L.execute('''
BO3StackListMerge.provider = "3259923232"
DataSources.StartMenuGameOptions = ListHelper_SetupDataSource("StartMenuGameOptions", function()
    return {row("RESUME"), row("RESTART", RestartGame), row("END GAME", QuitGame_MP), row("OPTIONS"), row("MUTATORS")}
end)
BO3StackListMerge.provider = "3636869121"
DataSources.StartMenuGameOptions = ListHelper_SetupDataSource("StartMenuGameOptions", function()
    return {row("^3Resume"), row("KILLFEED SETTINGS"), row("RESTART LEVEL", RestartGame), row("END GAME", QuitGame_MP)}
end)
BO3StackListMerge.provider = nil
''')
assert L.eval('texts("StartMenuGameOptions")') == '^3Resume,KILLFEED SETTINGS,OPTIONS,MUTATORS,RESTART LEVEL,END GAME', \
    L.eval('texts("StartMenuGameOptions")')
assert L.eval('table.concat(BO3StackListMerge.overlaid, " ")') == 'StartMenuGameOptions:3259923232>3636869121'

# The other load order: Weaponry wins, Killfeed's own row joins.
L = runtime()
L.execute('''
BO3StackListMerge.provider = "3636869121"
DataSources.StartMenuGameOptions = ListHelper_SetupDataSource("StartMenuGameOptions", function()
    return {row("RESUME"), row("KILLFEED SETTINGS"), row("RESTART LEVEL", RestartGame), row("END GAME", QuitGame_MP)}
end)
BO3StackListMerge.provider = "3259923232"
DataSources.StartMenuGameOptions = ListHelper_SetupDataSource("StartMenuGameOptions", function()
    return {row("RESUME"), row("RESTART", RestartGame), row("END GAME", QuitGame_MP), row("OPTIONS"), row("MUTATORS")}
end)
''')
assert L.eval('texts("StartMenuGameOptions")') == 'RESUME,KILLFEED SETTINGS,RESTART,END GAME,OPTIONS,MUTATORS', \
    L.eval('texts("StartMenuGameOptions")')

# A provider redefining its own source, or a stock module after a provider's,
# replaces it as before; a failing earlier source is skipped.
L = runtime()
L.execute('''
BO3StackListMerge.provider = "A"
DataSources.L = ListHelper_SetupDataSource("L", function() return {row("ONE")} end)
DataSources.L = ListHelper_SetupDataSource("L", function() return {row("TWO")} end)
''')
assert L.eval('texts("L")') == 'TWO'
L.execute('''
BO3StackListMerge.provider = nil
DataSources.L = ListHelper_SetupDataSource("L", function() return {row("STOCK")} end)
''')
assert L.eval('texts("L")') == 'STOCK'
L.execute('''
BO3StackListMerge.provider = "A"
DataSources.M = ListHelper_SetupDataSource("M", function() error("broken") end)
BO3StackListMerge.provider = "B"
DataSources.M = ListHelper_SetupDataSource("M", function() return {row("B ROW")} end)
''')
assert L.eval('texts("M")') == 'B ROW'
# Three providers chain: each earlier source's new rows survive once.
L.execute('''
BO3StackListMerge.provider = "A"
DataSources.N = ListHelper_SetupDataSource("N", function() return {row("A"), row("QUIT", QuitGame_MP)} end)
BO3StackListMerge.provider = "B"
DataSources.N = ListHelper_SetupDataSource("N", function() return {row("B"), row("A"), row("QUIT", QuitGame_MP)} end)
BO3StackListMerge.provider = "C"
DataSources.N = ListHelper_SetupDataSource("N", function() return {row("C"), row("QUIT", QuitGame_MP)} end)
''')
assert L.eval('texts("N")') == 'C,B,A,QUIT', L.eval('texts("N")')

# Rows without display text (tabs, images) are never copied.
L.execute('''
BO3StackListMerge.provider = "A"
DataSources.T = ListHelper_SetupDataSource("T", function() return {{models = {tabName = "A TAB"}}} end)
BO3StackListMerge.provider = "B"
DataSources.T = ListHelper_SetupDataSource("T", function() return {{models = {tabName = "B TAB"}}} end)
local list = {} DataSources.T.prepare(0, list) assert(#list.rows == 1 and list.rows[1].models.tabName == "B TAB")
''')

# Donor modules (#37: AAE wins startmenu_gameoptions_zm, Spiritual's private
# run defines its own source): the donor's new rows join the winner's list.
L = runtime()
L.execute('''
DataSources.StartMenuGameOptionsELMG = ListHelper_SetupDataSource("StartMenuGameOptionsELMG", function()
    return {row("RESUME"), row("AAE OPTIONS"), row("END GAME", QuitGame_MP)}
end)
''')
L.execute(donor_environment)
L.execute('''
local e = BO3StackListDonorEnvironment
setfenv(function()
    DataSources.ModStartMenuGameOptions = ListHelper_SetupDataSource("ModStartMenuGameOptions", function()
        return {row("RESUME"), row("MOD OPTIONS"), row("END GAME", QuitGame_MP)}
    end)
end, e)()
assert(rawget(DataSources, "ModStartMenuGameOptions") == nil, "the donor run stays private")
assert(BO3StackListMerge.adopt(e, "ModStartMenuGameOptions", "StartMenuGameOptionsELMG"))
assert(BO3StackListMerge.merge("StartMenuGameOptionsELMG"))
assert(BO3StackListMerge.merge("StartMenuGameOptionsELMG"), "merging twice is harmless")
''')
assert L.eval('texts("StartMenuGameOptionsELMG")') == 'RESUME,AAE OPTIONS,MOD OPTIONS,END GAME', \
    L.eval('texts("StartMenuGameOptionsELMG")')
assert L.eval('BO3StackListMerge.merge("Missing")') is False
assert L.eval('BO3StackListMerge.mirrored') is None, 'a private-only donor list counted as public'

# The other order (#37 with Spiritual above AAE): Spiritual's version wins, AAE
# donates, and AAE's list is also public, restored for AAE's own pause menu.
# Both lists show both mods' rows, each list's own rows first.
L = runtime()
L.execute('''
DataSources.ModStartMenuGameOptions = ListHelper_SetupDataSource("ModStartMenuGameOptions", function()
    return {row("RESUME"), row("RESTART", RestartGame), row("MOD OPTIONS"), row("END GAME", QuitGame_MP)}
end)
DataSources.StartMenuGameOptionsELMG = ListHelper_SetupDataSource("StartMenuGameOptionsELMG", function()
    return {row("THIRD PERSON"), row("MUSIC"), row("RESTART", RestartGame), row("END GAME", QuitGame_MP)}
end)
''')
L.execute(donor_environment)
L.execute('''
local e = BO3StackListDonorEnvironment
setfenv(function()
    DataSources.StartMenuGameOptionsELMG = ListHelper_SetupDataSource("StartMenuGameOptionsELMG", function()
        return {row("THIRD PERSON"), row("MUSIC"), row("RESTART", RestartGame), row("END GAME", QuitGame_MP)}
    end)
end, e)()
assert(BO3StackListMerge.adopt(e, "StartMenuGameOptionsELMG", "ModStartMenuGameOptions"))
assert(BO3StackListMerge.merge("ModStartMenuGameOptions"))
assert(BO3StackListMerge.merge("ModStartMenuGameOptions"), "merging twice is harmless")
assert(BO3StackListMerge.mirrored == 1, "public donor list not merged")
''')
assert L.eval('texts("ModStartMenuGameOptions")') == 'RESUME,THIRD PERSON,MUSIC,RESTART,MOD OPTIONS,END GAME', \
    L.eval('texts("ModStartMenuGameOptions")')
assert L.eval('texts("StartMenuGameOptionsELMG")') == 'THIRD PERSON,MUSIC,RESUME,MOD OPTIONS,RESTART,END GAME', \
    L.eval('texts("StartMenuGameOptionsELMG")')

# Rows naming the same words by different localization keys are one row
# (H2: Spiritual's and Girls' Frontline's Resume Game); a failing or empty
# localization falls back to the key.
L = runtime()
L.execute('''
local words = {MENU_RESUME_GAME_CAPS = "RESUME GAME", MENU_RESUMEGAME = "Resume Game", BROKEN = ""}
Engine = {Localize = function(key) if key == "FAILS" then error("no string") end return words[key] or key end}
BO3StackListMerge.provider = "3019676071"
DataSources.StartMenuGameOptions = ListHelper_SetupDataSource("StartMenuGameOptions", function()
    return {row("MENU_RESUMEGAME"), row("FAILS"), row("BROKEN"), row("QUIT", QuitGame_MP)}
end)
BO3StackListMerge.provider = "3772323704"
DataSources.StartMenuGameOptions = ListHelper_SetupDataSource("StartMenuGameOptions", function()
    return {row("MENU_RESUME_GAME_CAPS"), row("MOD OPTIONS"), row("END GAME", QuitGame_MP)}
end)
''')
assert L.eval('texts("StartMenuGameOptions")') == 'MENU_RESUME_GAME_CAPS,MOD OPTIONS,FAILS,BROKEN,END GAME', \
    L.eval('texts("StartMenuGameOptions")')

print('List merge: stock replacement kept, cross-provider overlays in both orders, own/stock redefinitions, '
      'failing and chained sources, text-less rows, donor merges, public donor lists and localized row text passed.')
