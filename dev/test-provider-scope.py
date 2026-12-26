"""Provider-scoped Engine.UsingModsUgcName and fs_game normalization (lupa)."""
import re, lupa
src = open(__import__('pathlib').Path(__file__).resolve().parents[1]/'native'/'src'/'extension.cpp', encoding='utf-8').read()
install = re.search(r'provider_scope_install=R"lua\((.*?)\)lua"', src, re.S).group(1)
L = lupa.LuaRuntime()
L.execute('''
writes={}
Engine={UsingModsUgcName=function() return "tf" end, SetDvar=function(n,v) writes[#writes+1]=n.."="..tostring(v) end}
''')
push = install + 'local s=BO3StackProviderScope\nfor i=#s,1,-1 do s[i]=nil end\ns.providers={["aae"]=true,["uem"]=true,["tf"]=true,}\ns[#s+1]="aae"'
L.execute(push)
assert L.eval('Engine.UsingModsUgcName()') == 'aae'
L.execute('workshopid=Engine.UsingModsUgcName()')
L.execute(install + 'local s=BO3StackProviderScope s[#s]=nil')  # reinstall is a no-op, pop
assert L.eval('Engine.UsingModsUgcName()') == 'tf'
L.execute('Engine.SetDvar("fs_game", workshopid) Engine.SetDvar("FS_GAME","uem") Engine.SetDvar("fs_game","usermaps") Engine.SetDvar("other","aae")')
got = list(L.eval('writes').values())
assert got == ['fs_game=tf', 'FS_GAME=tf', 'fs_game=usermaps', 'other=aae'], got
print('provider scope + fs_game normalization ok', got)
