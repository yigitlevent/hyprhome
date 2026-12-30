-- Used by install.sh when it takes Phantomat out: writes what was set there, and
-- differs from the new settings, into hyprhome's own settings files.
--
--   lua carry-settings.lua <old settings> <old tuning> <new settings> <new tuning> <known names>

local old_file, old_tuning, new_file, new_tuning, names = table.unpack(arg)

local known = {}
for name in names:gmatch("%S+") do
  known[name] = true
end

-- Runs a settings file with a stand-in for Hyprland, and returns what it sets
-- for the plugin as { ["canvas:min_zoom"] = 0.05, ... }.
local function settings_of(file, plugin)
  local found = {}
  local function collect(prefix, values)
    for key, value in pairs(values) do
      if type(value) == "table" then
        collect(prefix .. key .. ":", value)
      else
        found[prefix .. key] = value
      end
    end
  end
  local nothing
  nothing = setmetatable({}, {
    __index = function() return nothing end,
    __call = function() return nothing end,
  })
  local hl = setmetatable({
    get_loaded_plugins = function() return { { name = plugin } } end,
    config = function(values)
      if type(values.plugin) == "table" and type(values.plugin[plugin]) == "table" then
        collect("", values.plugin[plugin])
      end
    end,
  }, { __index = function() return nothing end })
  local environment = setmetatable({ hl = hl, dofile = function() return {} end }, { __index = _G })
  assert(loadfile(file, "t", environment))()
  return found
end

local function written(value)
  return type(value) == "string" and string.format("%q", value) or tostring(value)
end

local function sorted(values)
  local keys = {}
  for key in pairs(values) do
    keys[#keys + 1] = key
  end
  table.sort(keys)
  return keys
end

local function read(file)
  local f = io.open(file)
  if not f then
    return nil
  end
  local text = f:read("a")
  f:close()
  return text
end

local function write(file, text)
  local f = assert(io.open(file, "w"))
  f:write(text)
  f:close()
end

if read(old_file) then
  local before, now, lines = settings_of(old_file, "spatialoverview"), settings_of(new_file, "hyprhome"), {}
  before["animation:bezier"] = nil -- its curve has another name now
  for _, key in ipairs(sorted(before)) do
    if known[key] and before[key] ~= now[key] then
      local tree, tail = "", ""
      for part in key:gmatch("[^:]+") do
        tree, tail = tree .. part .. " = { ", tail .. " }"
      end
      lines[#lines + 1] = "hl.config({ plugin = { hyprhome = { " .. tree:sub(1, -3) .. written(before[key]) .. tail:sub(3) .. " } } })"
    end
  end
  if #lines > 0 then
    local text, mark = read(new_file), "-- What you changed live wins"
    local at = assert(text:find(mark, 1, true), "the place for them is missing in " .. new_file)
    write(new_file, text:sub(1, at - 1) .. "-- From your Phantomat settings.\n" .. table.concat(lines, "\n") .. "\n\n" .. text:sub(at))
    print("  settings carried over from Phantomat: " .. #lines)
  end
end

local tuned = read(old_tuning)
if tuned and not read(new_tuning) then
  local out = {}
  for line in tuned:gmatch("[^\n]+") do
    local key = line:match('^%s*%["([%w_:]+)"%]')
    if not line:match("^%s*%-%-") and (not key or known[key]) then
      out[#out + 1] = line
    end
  end
  write(new_tuning, table.concat(out, "\n") .. "\n")
  print("  what you changed live is carried over too")
end
