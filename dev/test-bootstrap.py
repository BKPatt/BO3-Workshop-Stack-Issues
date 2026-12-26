"""Exercise the production startup bootstrap against client/install fixtures."""
from pathlib import Path
from lupa.lua51 import LuaRuntime

source = (Path(__file__).resolve().parents[1] / 'workshop/ui/bo3stack/bootstrap.lua').read_text()

def run(selected, files=(), loadlib='real', result=True):
    lua = LuaRuntime()
    lua.globals().selected = selected
    lua.globals().pyfiles = lua.table(*files)
    lua.globals().mode = loadlib
    lua.globals().result = result
    lua.execute(r'''
        tried, errors, initialized = {}, {}, false
        Enum = {errorCode = {ERROR_UI = 1}}
        Engine = {UsingModsUgcName = function() return selected end,
            ComError = function(_, text) table.insert(errors, text) end}
        local files = {}
        for _, f in ipairs(pyfiles) do files[f] = true end
        local package = {}
        if mode == 'real' then
            package.loadlib = function(path, entry)
                table.insert(tried, path)
                assert(entry == 'BO3Stack_Initialize')
                if files[path] then return function() initialized = true; return result end end
                return nil, 'The specified module could not be found.', 'open'
            end
        elseif mode == 'stub' then
            package.loadlib = function(path) table.insert(tried, path); return nil end
        end
        function require(name) assert(name == 'package'); return package end
    ''')
    lua.execute(source)
    g = lua.globals()
    return list(g.tried.values()), list(g.errors.values()), g.initialized

tried, errors, ok = run('3798094543', ['../../workshop/content/311210/3798094543/bo3_stack.dll'])
assert ok and not errors and tried == ['../../workshop/content/311210/3798094543/bo3_stack.dll'], (tried, errors)
# Community clients keep mods under ./mods/<id>/zone or ./mods/<id>.
tried, errors, ok = run('3798094543', ['./mods/3798094543/zone/bo3_stack.dll'])
assert ok and not errors and tried[-1] == './mods/3798094543/zone/bo3_stack.dll', tried
tried, errors, ok = run('3798094543', ['./mods/3798094543/bo3_stack.dll'])
assert ok and len(tried) == 3, tried
tried, errors, ok = run('my_stack_copy', ['./mods/my_stack_copy/bo3_stack.dll'])
assert ok and tried == ['./mods/my_stack_copy/zone/bo3_stack.dll', './mods/my_stack_copy/bo3_stack.dll'], tried
tried, errors, ok = run('bo3_workshop_stack', ['./mods/bo3_workshop_stack/zone/bo3_stack.dll'])
assert ok and len(tried) == 1
# Missing everywhere: list every folder tried.
tried, errors, ok = run('3798094543')
assert not ok and len(errors) == 1 and 'Tried:' in errors[0] and './mods/3798094543/' in errors[0], errors
# A client that stubs loadlib, or removes it, gets client instructions.
tried, errors, ok = run('3798094543', loadlib='stub')
assert len(errors) == 1 and '-unsafe-lua' in errors[0] and 'refused' in errors[0], errors
tried, errors, ok = run('3798094543', loadlib='none')
assert len(errors) == 1 and '-unsafe-lua' in errors[0] and 'blocks' in errors[0], errors
# A native failure reports itself; no second generic error.
tried, errors, ok = run('3798094543', ['../../workshop/content/311210/3798094543/bo3_stack.dll'], result=None)
assert ok and not errors
tried, errors, ok = run('../escape')
assert len(errors) == 1 and 'Cannot identify' in errors[0] and not tried
print('Bootstrap: Steam folder, client mods folders (with/without zone, numeric/named), missing DLL listing, '
      'stubbed/removed loadlib guidance, native failure passthrough and path-escape refusal passed.')
