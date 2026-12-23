local M = {}

local number_words = {
    one = "1", two = "2", three = "3", four = "4", five = "5",
    six = "6", seven = "7", eight = "8", nine = "9", ten = "10"
}

local function lower(value)
    return string.lower(value or "")
end

local function is_word(character)
    return character ~= "" and character:match("[%w]") ~= nil
end

local function is_ascii_alnum(character)
    return character ~= "" and character:match("[A-Za-z0-9]") ~= nil
end

local function is_boundary(text, position)
    return position <= 1 or not is_ascii_alnum(text:sub(position - 1, position - 1))
end

local function has_digit_after(text, position)
    return text:sub(position, position):match("%d") ~= nil
end

local function digits_at(text, position, maximum)
    local digits = text:sub(position):match("^(%d+)")
    if not digits or #digits > maximum then
        return nil
    end
    if has_digit_after(text, position + #digits) then
        return nil
    end
    return tonumber(digits), position + #digits
end

local function skip_separators(text, position)
    while text:sub(position, position):match("[%s%._%-]") do
        position = position + 1
    end
    return position
end

local function episode_marker(text, position)
    if text:sub(position, position + 6) == "episode" then
        return position + 7
    end
    if text:sub(position, position + 1) == "ep" then
        return position + 2
    end
    if text:sub(position, position) == "e" then
        position = position + 1
        if text:sub(position, position) == "p" then
            position = position + 1
        end
        return position
    end
    return nil
end

local function marked_episode(text, position, maximum)
    position = skip_separators(text, position)
    position = episode_marker(text, position)
    if not position then
        return nil
    end
    position = skip_separators(text, position)
    return digits_at(text, position, maximum)
end

local function find_s_tagged(text)
    local position = 1
    while true do
        local start = text:find("s", position, true)
        if not start then
            return nil
        end
        position = start + 1
        if is_boundary(text, start) then
            local season, after_season = digits_at(text, start + 1, 2)
            if season then
                local episode, after_episode = marked_episode(text, after_season, 3)
                if episode then
                    return season, episode, start, after_episode
                end
            end
        end
    end
end

local function find_cross_format(text, reject_aspect_ratio)
    local position = 1
    while true do
        local start, end_position, season_text, episode_text =
            text:find("(%d+)x(%d+)", position)
        if not start then
            return nil
        end
        position = start + 1
        if is_boundary(text, start) and #season_text <= 2 and #episode_text <= 3 and
            not has_digit_after(text, end_position + 1) then
            local season = tonumber(season_text)
            local episode = tonumber(episode_text)
            local ratio = (season == 4 and episode == 3) or
                (season == 16 and (episode == 9 or episode == 10)) or
                (season == 21 and episode == 9)
            if not reject_aspect_ratio or not ratio then
                return season, episode, start, end_position + 1
            end
        end
    end
end

local function find_season_word(text, from_position)
    local position = from_position or 1
    while true do
        local start = text:find("season", position, true)
        if not start then
            return nil
        end
        position = start + 1
        if is_boundary(text, start) then
            local after_word = skip_separators(text, start + 6)
            local season, after_season = digits_at(text, after_word, 3)
            if season then
                return season, after_season, start
            end
        end
    end
end

local function find_season_forms(text)
    local season, after_season, start = find_season_word(text)
    while season do
        local episode, after_episode = marked_episode(text, after_season, 3)
        if episode then
            return season, episode, start, after_episode
        end

        local separator_start = after_season
        while not is_word(text:sub(separator_start, separator_start)) and
            text:sub(separator_start, separator_start) ~= "" do
            separator_start = separator_start + 1
        end
        if separator_start > after_season then
            local separated_episode, end_position = digits_at(text, separator_start, 3)
            if separated_episode then
                local suffix = text:sub(end_position, end_position)
                if suffix == "v" then
                    local version = text:sub(end_position + 1):match("^(%d+)")
                    if version then
                        end_position = end_position + 1 + #version
                    end
                end
                if not is_ascii_alnum(text:sub(end_position, end_position)) then
                    return season, separated_episode, start, end_position
                end
            end
        end

        season, after_season, start = find_season_word(text, start + 1)
    end
    return nil
end

local function find_s_separated(text)
    local position = 1
    while true do
        local start = text:find("s", position, true)
        if not start then
            return nil
        end
        position = start + 1
        if is_boundary(text, start) then
            local season, after_season = digits_at(text, start + 1, 2)
            if season then
                local separator_start = after_season
                while not is_word(text:sub(separator_start, separator_start)) and
                    text:sub(separator_start, separator_start) ~= "" do
                    separator_start = separator_start + 1
                end
                if separator_start > after_season then
                    local episode, end_position = digits_at(text, separator_start, 3)
                    if episode then
                        local suffix = text:sub(end_position, end_position)
                        if suffix == "v" then
                            local version = text:sub(end_position + 1):match("^(%d+)")
                            if version then
                                end_position = end_position + 1 + #version
                            end
                        end
                        if not is_ascii_alnum(text:sub(end_position, end_position)) then
                            return season, episode, start, end_position
                        end
                    end
                end
            end
        end
    end
end

local function find_episode_only(text)
    local position = 1
    while true do
        local start = text:find("e", position, true)
        if not start then
            return nil
        end
        position = start + 1
        if is_boundary(text, start) then
            local marker_end = episode_marker(text, start)
            if marker_end then
                local episode, after_episode = digits_at(text, skip_separators(text, marker_end), 2)
                if episode then
                    return episode, start, after_episode
                end
            end
        end
    end
end

local function season_from_folders(folders)
    for _, folder in ipairs(folders or {}) do
        local text = lower(folder)
        local position = 1
        while true do
            local start = text:find("season", position, true)
            if not start then
                break
            end
            position = start + 1
            if is_boundary(text, start) then
                local number_start = skip_separators(text, start + 6)
                local season = digits_at(text, number_start, 3)
                if season then
                    return season
                end
            end
        end
    end
    return 0
end

local function parse_name(name, folders, reject_aspect_ratio)
    local text = lower(name)
    local season, episode, start = find_s_tagged(text)
    if season then
        return season, episode, start
    end

    season, episode, start = find_cross_format(text, reject_aspect_ratio)
    if season then
        return season, episode, start
    end

    season, episode, start = find_season_forms(text)
    if season then
        return season, episode, start
    end

    season, episode, start = find_s_separated(text)
    if season then
        return season, episode, start
    end

    episode, start = find_episode_only(text)
    if episode then
        local folder_season = season_from_folders(folders)
        if folder_season > 0 then
            return folder_season, episode, start
        end
    end
    return 0, 0, nil
end

function M.parseSeasonEpisode(file_name, folders)
    local season, episode = parse_name(file_name, folders, true)
    return season, episode
end

function M.episodeTokenStart(file_name)
    local text = lower(file_name)
    local starts = {}
    local _, _, start = find_s_tagged(text)
    if start then starts[#starts + 1] = start end
    _, _, start = find_cross_format(text, false)
    if start then starts[#starts + 1] = start end
    _, _, start = find_season_forms(text)
    if start then starts[#starts + 1] = start end
    _, _, start = find_s_separated(text)
    if start then starts[#starts + 1] = start end
    local _, episode_only_start = find_episode_only(text)
    if episode_only_start then starts[#starts + 1] = episode_only_start end
    table.sort(starts)
    return starts[1] or 0
end

function M.showTitlePrefix(base_name)
    local start = M.episodeTokenStart(base_name)
    local prefix
    if start == 0 then
        -- No episode token found (movie): use the full name as the title prefix.
        -- This preserves "Part Two", "Part 2", etc. as part of the movie title.
        prefix = base_name
    elseif start <= 1 then
        -- Episode token at the very start (e.g., "Episode 1.mkv"): generic name.
        return ""
    else
        prefix = base_name:sub(1, start - 1)
    end
    local depth = 0
    local cleaned = {}
    for index = 1, #prefix do
        local character = prefix:sub(index, index)
        if character == "[" or character == "(" then
            depth = depth + 1
        elseif character == "]" or character == ")" then
            depth = math.max(0, depth - 1)
        elseif depth == 0 then
            if character == "." or character == "_" or character == "-" or character == "+" then
                cleaned[#cleaned + 1] = " "
            else
                cleaned[#cleaned + 1] = character
            end
        end
    end
    local title = table.concat(cleaned):gsub("%s+", " "):gsub("^%s+", ""):gsub("%s+$", "")
    local folded = lower(title)
    local generic = false
    for _, marker in ipairs({"episode", "ep", "e", "season", "s", "part", "chapter", "ch"}) do
        if folded:match("^" .. marker .. "%s*%d*$") then
            generic = true
            break
        end
        -- Also match word numbers for "part" (e.g., "part one", "part two",
        -- "part three"). Lua patterns have no alternation, so match the word
        -- and look it up instead of writing a regex-style (one|two|...) group.
        if marker == "part" then
            local number = folded:match("^part%s+(%a+)%s*$")
            if number and number_words[number] then
                generic = true
                break
            end
        end
    end
    if generic then
        return ""
    end
    -- A movie "Part Two" is the sequel, so it becomes the entry number:
    -- "Example Movie.Part.Two" -> "Example Movie 2". Episode names never reach this branch.
    title = title:gsub("([Pp][Aa][Rr][Tt])%s+(%w+)", function(_part, word)
        local number = number_words[lower(word)]
        if number then return number end
        if word:match("^%d%d?$") then return word end
        return nil
    end)
    return title
end

function M.releaseEpisodeNumber(file_name, base_name)
    local text = lower(file_name)
    local position = 1
    while true do
        local start = text:find("e", position, true)
        if not start then break end
        position = start + 1
        if is_boundary(text, start) then
            local marker_end = episode_marker(text, start)
            if marker_end then
                local optional_separator = marker_end
                while text:sub(optional_separator, optional_separator):match("%s") do
                    optional_separator = optional_separator + 1
                end
                local character = text:sub(optional_separator, optional_separator)
                if character == "." or character == "_" or character == "-" then
                    optional_separator = optional_separator + 1
                end
                while text:sub(optional_separator, optional_separator):match("%s") do
                    optional_separator = optional_separator + 1
                end
                local episode, after_episode = digits_at(text, optional_separator, 3)
                if episode and not is_word(text:sub(after_episode, after_episode)) and episode > 0 then
                    return episode
                end
            end
        end
    end

    position = 1
    while true do
        local start, after_digits, digits = text:find("(%d+)", position)
        if not start then break end
        position = start + 1
        if (start == 1 or not has_digit_after(text, start - 1)) and #digits <= 3 then
            local suffix = after_digits
            if text:sub(suffix, suffix) == "v" then
                local version = text:sub(suffix + 1):match("^(%d+)")
                if version then suffix = suffix + 1 + #version end
            end
            while text:sub(suffix, suffix):match("%s") do
                suffix = suffix + 1
            end
            local dash = text:sub(suffix, suffix)
            if dash == "-" or dash == "–" or dash == "—" then
                local episode = tonumber(digits)
                if episode > 0 then return episode end
            end
        end
    end

    for _, dash in ipairs({"-", "–", "—"}) do
        position = 1
        while true do
            local start = text:find(dash, position, true)
            if not start then break end
            position = start + #dash
            if start == 1 or not is_ascii_alnum(text:sub(start - 1, start - 1)) then
                local number_start = start + #dash
                while text:sub(number_start, number_start):match("%s") do
                    number_start = number_start + 1
                end
                local episode, after_episode = digits_at(text, number_start, 3)
                if episode then
                    local suffix = after_episode
                    if text:sub(suffix, suffix) == "v" then
                        local version = text:sub(suffix + 1):match("^(%d+)")
                        if version then suffix = suffix + 1 + #version end
                    end
                    if not is_ascii_alnum(text:sub(suffix, suffix)) and episode > 0 then
                        return episode
                    end
                end
            end
        end
    end

    local leading = text:match("^%s*(%d+)")
    if leading and #leading <= 3 then
        local _, number_end = text:find("^%s*%d+")
        local rest = text:sub(number_end + 1)
        if rest:sub(1, 1) == "v" then
            rest = rest:sub(2):gsub("^%d+", "")
        end
        if rest:sub(1, 1):match("[%s%._%-]") or rest:sub(1, 1) == "–" or
            rest:sub(1, 1) == "—" then
            local episode = tonumber(leading)
            if episode > 0 then return episode end
        end
    end

    local stripped = lower(base_name)
    stripped = stripped:gsub("%b[]", ""):gsub("%b()", ""):gsub("%b{}", "")
    for _, separator in ipairs({"-", "_", "–", "—"}) do
        position = 1
        while true do
            local start = stripped:find(separator, position, true)
            if not start then break end
            position = start + #separator
            local episode, suffix = digits_at(stripped, position, 3)
            if episode then
                if stripped:sub(suffix, suffix) == "v" then
                    local version = stripped:sub(suffix + 1):match("^(%d+)")
                    if version then suffix = suffix + 1 + #version end
                end
                if stripped:sub(suffix):match("^[^%w]*$") and episode > 0 then
                    return episode
                end
            end
        end
    end
    return nil
end

local function sequence_episode_number(file_name, base_name)
    local text = lower(file_name)
    for _, dash in ipairs({"-", "–", "—"}) do
        local position = 1
        while true do
            local start = text:find(dash, position, true)
            if not start then break end
            position = start + #dash
            if start > 1 and text:sub(start - 1, start - 1):match("%s") then
                local number_start = start + #dash
                while text:sub(number_start, number_start):match("%s") do
                    number_start = number_start + 1
                end
                local episode, after_episode = digits_at(text, number_start, 3)
                if episode ~= nil then
                    local suffix = after_episode
                    if text:sub(suffix, suffix) == "v" then
                        local version = text:sub(suffix + 1):match("^(%d+)")
                        if version then suffix = suffix + 1 + #version end
                    end
                    if not is_ascii_alnum(text:sub(suffix, suffix)) then return episode end
                end
            end
        end
    end
    return M.releaseEpisodeNumber(file_name, base_name)
end

function M.findNextEpisode(current_path, current_folders, candidates)
    local current_name = current_path:match("([^/\\]+)$") or current_path
    local season, episode = parse_name(current_name, current_folders, true)
    if season <= 0 then
        episode = sequence_episode_number(
            current_name, current_name:match("^(.*)%.[^.]*$") or current_name)
    end
    if not episode then return nil end
    local wanted = episode + 1

    for _, candidate in ipairs(candidates or {}) do
        local candidate_name = candidate:match("([^/\\]+)$") or candidate
        if candidate ~= current_path and M.isMediaFile(candidate_name) then
            local candidate_season, candidate_episode = parse_name(candidate_name, current_folders, true)
            if season > 0 then
                if candidate_season == season and candidate_episode == wanted then
                    return candidate
                end
            else
                if candidate_season <= 0 then
                    candidate_episode = sequence_episode_number(
                        candidate_name, candidate_name:match("^(.*)%.[^.]*$") or candidate_name)
                end
                if candidate_episode == wanted then
                    return candidate
                end
            end
        end
    end
    return nil
end

local media_extensions = {
    mp4 = true, mkv = true, avi = true, mov = true, webm = true, flv = true,
    wmv = true, m4v = true, ts = true, mp3 = true, flac = true, wav = true,
    m4a = true, opus = true, ogg = true, aac = true,
}

function M.isMediaFile(file_name)
    local name = lower(file_name)
    if name:sub(-4) == ".!qb" then name = name:sub(1, -5) end
    local extension = name:match("%.([^.]*)$")
    return extension ~= nil and media_extensions[extension] == true
end

local credits_prefixes = {"credit", "outro", "ending", "closing", "endcard", "endroll", "staffroll"}
local credits_exact = {["end"] = true, ed = true}

function M.isCreditsChapterTitle(title)
    local words = {}
    for word in lower(title):gmatch("[a-z0-9]+") do
        words[#words + 1] = word
    end
    local prepositions = {post = true, after = true, mid = true}
    for index, word in ipairs(words) do
        local is_credit = credits_exact[word] or word:match("^ed%d?%d?$")
        for _, prefix in ipairs(credits_prefixes) do
            if is_credit then break end
            if word:sub(1, #prefix) == prefix then is_credit = true end
        end
        if is_credit then
            if word:sub(1, 6) == "credit" and index > 1 and prepositions[words[index - 1]] then
                is_credit = false
            end
            if is_credit then return true end
        end
    end
    for index = 1, #words - 1 do
        if words[index] == "staff" and words[index + 1] == "roll" then return true end
    end
    return false
end

local function preview_title(title)
    local found = false
    for word in lower(title):gmatch("[a-z0-9]+") do
        if word:sub(1, 7) == "preview" or word == "pv" or word == "next" then
            found = true
            break
        end
    end
    return found
end

local function previous_meaningful(chapters, chapter, tolerance)
    local previous = nil
    for _, candidate in ipairs(chapters) do
        if candidate ~= chapter and candidate.start < chapter.start - tolerance and
            not preview_title(candidate.title) and
            (not previous or candidate.start > previous.start) then
            previous = candidate
        end
    end
    return previous
end

function M.isInsideCreditsChapter(chapters, position)
    local tolerance = 0.5
    local containing = nil
    for _, chapter in ipairs(chapters) do
        local finish = chapter.finish > chapter.start and chapter.finish or math.huge
        if position >= chapter.start - tolerance and position <= finish + tolerance and
            (not containing or chapter.start >= containing.start) then
            containing = chapter
        end
    end
    if not containing then return false end

    local previous = previous_meaningful(chapters, containing, tolerance)
    local in_credits = M.isCreditsChapterTitle(containing.title)
    local in_trailing_preview = preview_title(containing.title) and previous and
        M.isCreditsChapterTitle(previous.title)
    if not in_credits and not in_trailing_preview then return false end

    for _, chapter in ipairs(chapters) do
        if chapter ~= containing and chapter.start >= containing.start - tolerance and
            not M.isCreditsChapterTitle(chapter.title) and not preview_title(chapter.title) then
            return false
        end
    end
    return true
end

function M.isInsideShortFinalChapter(chapters, position)
    local tolerance = 0.5
    local last = nil
    for _, chapter in ipairs(chapters) do
        if not last or chapter.start > last.start then last = chapter end
    end
    if not last or last.finish <= last.start or last.finish - last.start >= 20 then return false end
    return position >= last.start - tolerance and position <= last.finish + tolerance
end

function M.queueNextUp(path, player)
    if not path or path == "" then return end
    local queued = false
    player.register_event("file-loaded", function()
        if queued then return end
        queued = true
        player.commandv("loadfile", path, "append")
    end)
end

return M
