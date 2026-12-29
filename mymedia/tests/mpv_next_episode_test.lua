local script_path = assert(arg[1], "expected path to mymedia_next_episode.lua")
local directory = "/synthetic/Example Series/Season 1"
local episode1 = directory .. "/Example Series S01E01.mkv"
local episode2 = directory .. "/Example Series S01E02.mkv"
local episode3 = directory .. "/Example Series S01E03.mkv"

local current_path = episode1
local current_position = 1350
local current_duration = 1400
local chapter_list = {
    {time = 1300, title = "Credits"},
}
local callbacks = {}
local commands = {}
local overlay

package.preload["mp.options"] = function()
    return {
        read_options = function(options)
            options.next_up = episode2
        end,
    }
end

package.preload["mp.utils"] = function()
    return {
        split_path = function(path)
            local parent, name = path:match("^(.*)/([^/]+)$")
            if not parent then return ".", path end
            if parent == "" then parent = "/" end
            return parent, name
        end,
        join_path = function(parent, name)
            return (parent == "/" and parent or parent .. "/") .. name
        end,
        readdir = function(path, filter)
            assert(path == directory)
            assert(filter == "files")
            return {
                "Example Series S01E01.mkv",
                "Example Series S01E02.mkv",
                "Example Series S01E03.mkv",
            }
        end,
    }
end

mp = {
    msg = {warn = function(message) error(message) end},
    register_event = function(name, callback)
        callbacks[name] = callbacks[name] or {}
        table.insert(callbacks[name], callback)
    end,
    observe_property = function() end,
    get_property = function(name)
        if name == "path" then return current_path end
        return ""
    end,
    get_property_number = function(name)
        if name == "time-pos" then return current_position end
        if name == "duration" then return current_duration end
    end,
    get_property_native = function(name)
        if name == "chapter-list" then return chapter_list end
        return {}
    end,
    get_property_bool = function() return false end,
    get_osd_size = function() return 1920, 1080 end,
    create_osd_overlay = function()
        overlay = {update = function() end}
        return overlay
    end,
    set_mouse_area = function() end,
    set_key_bindings = function() end,
    enable_key_bindings = function() end,
    disable_key_bindings = function() end,
    add_timeout = function(_, callback)
        return {kill = function() end, callback = callback}
    end,
    commandv = function(...)
        table.insert(commands, {...})
    end,
}

local function emit(name)
    for _, callback in ipairs(callbacks[name] or {}) do
        callback()
    end
end

dofile(script_path)

emit("file-loaded")
assert(overlay.hidden == false, "first episode should show Next episode in credits")
assert(#commands == 1 and commands[1][2] == episode2,
    "first episode should queue its successor")

current_path = episode2
emit("file-loaded")
assert(overlay.hidden == false,
    "queued next episode should show Next episode in credits when it has a successor")
assert(#commands == 2 and commands[2][2] == episode3,
    "queued next episode should queue its own successor")

current_path = episode3
emit("file-loaded")
assert(overlay.hidden == true, "final episode must not show a button without a successor")
assert(#commands == 2, "final episode must not append a nonexistent successor")

print("mpv next-episode transition test passed")
