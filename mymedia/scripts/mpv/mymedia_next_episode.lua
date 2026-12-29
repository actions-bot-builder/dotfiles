-- MyMedia resolves this path in C++; both C++ and mpv load the same Lua rules.
local options = {
    next_up = "",
    next_title = "",
}

require("mp.options").read_options(options, "mymedia_next_episode")

local script_source = debug.getinfo(1, "S").source
local script_path = script_source:sub(1, 1) == "@" and script_source:sub(2) or script_source
local script_directory = script_path:match("^(.*[/])")
if script_directory then
    package.path = script_directory .. "?.lua;" .. package.path
end

local function decode_percent_encoding(value)
    return (value:gsub("%%(%x%x)", function(hex)
        return string.char(tonumber(hex, 16))
    end))
end

local media_logic = require("mymedia_media_logic")
local utils = require("mp.utils")
local next_up = decode_percent_encoding(options.next_up)
local next_title = decode_percent_encoding(options.next_title)
media_logic.queueNextUp(next_up, mp)

if next_up == "" then return end

if next_title ~= "" then
    mp.add_hook("on_load", 50, function()
        if mp.get_property("stream-open-filename", "") == next_up then
            mp.set_property("file-local-options/force-media-title", next_title)
        end
    end)
end

local button_section = "mymedia-next-episode"
local overlay = mp.create_osd_overlay("ass-events")
overlay.z = 2000

local active_path = nil
local button_visible = false
local next_episode_requested = false
local threshold_timer = nil
local seek_timer = nil

local function next_episode_for(path)
    if type(path) ~= "string" or path == "" then return nil end
    if path:match("^%a[%w+.-]*://") then return nil end

    local directory = utils.split_path(path)
    if not directory or directory == "" then return nil end

    local entries, err = utils.readdir(directory, "files")
    if not entries then
        mp.msg.warn("Could not list episode directory " .. directory .. ": " .. tostring(err))
        return nil
    end

    local candidates = {}
    for _, entry in ipairs(entries) do
        candidates[#candidates + 1] = utils.join_path(directory, entry)
    end
    table.sort(candidates)

    local folders = {}
    local parent = directory
    while parent and parent ~= "" do
        local next_parent, folder = utils.split_path(parent)
        if folder and folder ~= "" then
            folders[#folders + 1] = folder
        end
        if next_parent == parent then break end
        parent = next_parent
    end

    return media_logic.findNextEpisode(path, folders, candidates)
end

local function title_for_path(path)
    local _, filename = utils.split_path(path)
    return filename or path
end

local function queue_next_up(path)
    if path and path ~= "" then
        mp.commandv("loadfile", path, "append")
    end
end

local function clear_threshold_timer()
    if threshold_timer then
        threshold_timer:kill()
        threshold_timer = nil
    end
end

local function clear_mouse_area()
    mp.set_mouse_area(0, 0, 0, 0, button_section)
end

local function render_button()
    local width, height = mp.get_osd_size()
    if not width or not height or width <= 0 or height <= 0 then
        overlay.hidden = true
        overlay.data = ""
        overlay:update()
        clear_mouse_area()
        return
    end

    local button_width = math.min(260, width - 32)
    if button_width <= 0 then
        overlay.hidden = true
        overlay.data = ""
        overlay:update()
        clear_mouse_area()
        return
    end
    local button_height = 64
    local x = width - button_width - 20
    local y = 56

    overlay.res_x = width
    overlay.res_y = height
    overlay.hidden = not button_visible
    if button_visible then
        local background = string.format(
            "{\\an7\\pos(%d,%d)\\p1\\1c&H805A24&\\bord0\\shad0}" ..
                "m 0 0 l %d 0 %d %d 0 %d{\\p0}",
            x, y, button_width, button_width, button_height, button_height)
        local label = string.format(
            "{\\an5\\pos(%d,%d)\\fs30\\b1\\1c&HFFFFFF&\\bord0\\shad0}Next episode",
            x + button_width / 2, y + button_height / 2)
        overlay.data = background .. "\n" .. label
        mp.set_mouse_area(x, y, x + button_width, y + button_height, button_section)
    else
        overlay.data = ""
        clear_mouse_area()
    end
    overlay:update()
end

local function set_button_visible(visible)
    if button_visible == visible then return end
    button_visible = visible
    if button_visible then
        render_button()
        mp.enable_key_bindings(button_section)
    else
        mp.disable_key_bindings(button_section)
        render_button()
    end
end

local function chapters_for_playback(duration)
    local source = mp.get_property_native("chapter-list", {})
    local chapters = {}
    for index, chapter in ipairs(source) do
        local start = tonumber(chapter.time)
        if start then
            local next_chapter = source[index + 1]
            local finish = next_chapter and tonumber(next_chapter.time) or duration or 0
            chapters[#chapters + 1] = {
                start = start,
                finish = finish,
                title = chapter.title or "",
            }
        end
    end
    return chapters
end

local function refresh_button()
    clear_threshold_timer()

    if next_episode_requested or not active_path or not next_up or next_up == "" then
        set_button_visible(false)
        return
    end

    local position = mp.get_property_number("time-pos")
    local duration = mp.get_property_number("duration")
    local remaining = position and duration and duration > 0 and duration - position or nil
    local in_credits = position and media_logic.isInsideCreditsChapter(
        chapters_for_playback(duration), position)

    set_button_visible(in_credits == true or (remaining ~= nil and remaining >= 0 and remaining < 30))

    if not button_visible and remaining and remaining >= 30 and
        not mp.get_property_bool("pause", false) then
        threshold_timer = mp.add_timeout(math.max(0.05, remaining - 29.9), function()
            threshold_timer = nil
            refresh_button()
        end)
    end
end

local function on_next_episode()
    if not button_visible or next_episode_requested then return end
    next_episode_requested = true
    set_button_visible(false)
    mp.commandv("playlist-next")
end

mp.set_key_bindings({{"mbtn_left", on_next_episode}}, button_section, "force")
mp.disable_key_bindings(button_section)

mp.register_event("file-loaded", function()
    local path = mp.get_property("path")
    if not active_path then
        active_path = path
    elseif path ~= active_path then
        clear_threshold_timer()
        active_path = path
        next_episode_requested = false
        next_up = next_episode_for(path) or ""
        next_title = next_up ~= "" and title_for_path(next_up) or ""
        queue_next_up(next_up)
    end
    next_episode_requested = false
    refresh_button()
end)

mp.register_event("seek", function()
    if seek_timer then seek_timer:kill() end
    seek_timer = mp.add_timeout(0.05, function()
        seek_timer = nil
        refresh_button()
    end)
end)

mp.register_event("playback-restart", refresh_button)
mp.observe_property("chapter-list", "native", refresh_button)
mp.observe_property("chapter", "number", refresh_button)
mp.observe_property("duration", "number", refresh_button)
mp.observe_property("pause", "bool", refresh_button)
mp.observe_property("osd-dimensions", "native", function()
    if button_visible then render_button() end
end)
