-- Loaded by the front-end only when BO3 Workshop Stack is selected in MODS.
-- Uses HavokScript's native module API; no external process or download.
local ok, problem = pcall(function()
    local selected = Engine.UsingModsUgcName()
    -- Steam keeps subscribed items in the Workshop content folder. Community
    -- clients and manual installs keep mods under the game's own mods folder,
    -- with or without a zone subfolder.
    local folders = {}
    if selected == "bo3_workshop_stack" then
        folders = {"./mods/bo3_workshop_stack/zone/", "./mods/bo3_workshop_stack/"}
    elseif type(selected) == "string" and string.match(selected, "^%d+$") then
        folders = {"../../workshop/content/311210/" .. selected .. "/", "./mods/" .. selected .. "/zone/", "./mods/" .. selected .. "/"}
    elseif type(selected) == "string" and string.match(selected, "^[%w_%-]+$") then
        folders = {"./mods/" .. selected .. "/zone/", "./mods/" .. selected .. "/"}
    else
        error("Cannot identify this mod's installed folder: " .. tostring(selected))
    end
    local packages = require("package")
    if type(packages) ~= "table" or type(packages.loadlib) ~= "function" then
        error("This game client blocks native Lua modules, which Workshop Stack needs. " ..
            "BOIII-family clients (BOIII, T7x and similar): start the game with the -unsafe-lua launch option. " ..
            "Ezz: answer Yes when it asks to allow this mod's DLL. macOS ports cannot load Windows DLLs.")
    end
    local initialize
    local problems = {}
    for _, directory in ipairs(folders) do
        local loaded, loadProblem = packages.loadlib(directory .. "bo3_stack.dll", "BO3Stack_Initialize")
        if type(loaded) == "function" then
            initialize = loaded
            break
        end
        table.insert(problems, directory .. ": " .. tostring(loadProblem))
    end
    if not initialize then
        local blocked = true
        for _, text in ipairs(problems) do
            if not string.match(text, ": nil$") then blocked = false end
        end
        if blocked then
            -- A client that stubs loadlib returns nothing for every path.
            error("This game client refused to load bo3_stack.dll. " ..
                "BOIII-family clients: start the game with -unsafe-lua. Ezz: answer Yes when asked to allow the DLL. " ..
                "macOS ports cannot load Windows DLLs.")
        end
        error("Cannot load bo3_stack.dll. If Steam is still downloading this item, wait and restart BO3. Tried: " ..
            table.concat(problems, " | "))
    end
    if initialize() ~= true then
        -- The native entry shows the exact failure without accessing an
        -- unsupported Lua VM. Avoid replacing it with a second generic error.
        return
    end
end)
if not ok then
    Engine.ComError(Enum.errorCode.ERROR_UI, "BO3 Workshop Stack: " .. tostring(problem))
end
