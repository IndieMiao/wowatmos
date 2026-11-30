-- Settings window for wowatmos.dll. The DLL provides the global table WowAtmos
-- (Get/Set/Save/Reload/Defaults); this file must never overwrite it.
-- Lua 5.0 / WoW 1.12 API.

local WA = {}
WA.sliders = {}
WA.checks = {}
WA.updating = false

-- key, label, min, max, step
local SLIDERS_LEFT = {
  { "fog.density",       "Ground fog density",      0,     0.02,  0.0002 },
  { "fog.falloff",       "Ground fog falloff",      0.002, 0.3,   0.002 },
  { "fog.heightOffset",  "Ground fog height",       -50,   100,   1 },
  { "fog.belowBase",     "Fog floor (yards below)", 0,     100,   1 },
  { "fog.startDistance", "Fog start distance",      0,     100,   1 },
  { "fog.maxOpacity",    "Max opacity",             0,     1,     0.01 },
  { "fog.maxDistance",   "Max distance",            100,   3000,  50 },
  { "fog.skyAmount",     "Sky fog (x max distance)", 0,    1,     0.05 },
}

local SLIDERS_RIGHT = {
  { "fog2.density",      "Distance haze density",   0,     0.01,  0.0001 },
  { "fog2.falloff",      "Distance haze falloff",   0,     0.05,  0.0005 },
  { "fog2.heightOffset", "Distance haze height",    -100,  300,   5 },
  { "fog.brightness",    "Fog brightness",          0,     2,     0.05 },
  { "fog.sunScatter",    "Sun glow strength",       0,     1,     0.01 },
  { "fog.sunG",          "Sun glow tightness",      0,     0.95,  0.01 },
  { "fog.heightSmooth",  "Height follow (seconds)", 0,     10,    0.5 },
  { "general.indoorAmount", "Effects kept indoors", 0,   1,     0.05 },
}

local SLIDERS_NOISE = {
  { "fog.noiseAmount",    "Fog patches amount",     0,     1,     0.05 },
  { "fog.noiseScale",     "Fog patch size (yards)", 5,     300,   5 },
  { "fog.noiseFlatten",   "Fog patch flatness",     0.5,   8,     0.25 },
  { "fog.noiseDetail",    "Fog patch detail",       0,     1,     0.05 },
  { "fog.noiseWindDir",   "Wind direction",         0,     360,   5 },
  { "fog.noiseWindSpeed", "Wind speed (yards/s)",   0,     20,    0.5 },
}

local SLIDERS_RAYS = {
  { "rays.intensity",    "God rays intensity",      0,     2,     0.05 },
  { "rays.length",       "God rays length",         0.1,   1,     0.05 },
  { "rays.decay",        "God rays falloff",        0.9,   0.999, 0.001 },
  { "rays.angle",        "God rays angle (deg)",    5,     120,   1 },
}

local SLIDERS_WATER = {
  { "water.highlight",   "Water sun highlight",     0,     5,     0.1 },
  { "water.shininess",   "Water highlight sharpness", 20,  2000,  20 },
  { "water.reflection",  "Water reflection",        0,     1,     0.05 },
  { "water.ripple",      "Water ripples",           0,     1,     0.05 },
  { "water.rippleSize",  "Ripple size (yards)",     0.5,   20,    0.5 },
  { "water.rippleSpeed", "Ripple speed",            0,     1,     0.01 },
  { "water.highlightRipple", "Sun path width",       0,     1,     0.05 },
  { "water.highlightFresnel", "Sun glint by view angle", 0, 1,     0.05 },
  { "water.highlightFresnelPower", "Glint angle curve",  1,  8,     0.25 },
  { "water.highlightGrazingBoost", "Glint boost (flat view)", 1, 6, 0.1 },
  { "water.depthDensity", "Underwater depth fog",    0,     1,     0.01 },
}

local CHECKS = {
  { "general.enabled", "All effects" },
  { "fog.enabled",     "Height fog" },
  { "rays.enabled",    "God rays" },
  { "water.enabled",   "Water" },
}

local DEBUG_NAMES = { [0] = "off", "depth", "world grid", "fog opacity", "sun glow", "god rays" }

local function Print(msg)
  DEFAULT_CHAT_FRAME:AddMessage("|cff7fbfffWowAtmos|r: " .. msg)
end

local function Api()
  if type(WowAtmos) == "table" and WowAtmos.Get then return WowAtmos end
  return nil
end

local function Format(v, step)
  if step >= 1 then return string.format("%d", v) end
  if step >= 0.01 then return string.format("%.2f", v) end
  return string.format("%.4f", v)
end

-- round to the slider step so the ini doesn't fill with float noise
local function Snap(v, step)
  return math.floor(v / step + 0.5) * step
end

local function UpdateSliderText(s)
  getglobal(s:GetName() .. "Text"):SetText(s.label .. ": |cffffffff" .. Format(s:GetValue(), s.step) .. "|r")
end

local function MakeSlider(parent, def, x, y)
  local name = "WowAtmosSlider" .. string.gsub(def[1], "%.", "_")
  local s = CreateFrame("Slider", name, parent, "OptionsSliderTemplate")
  s:SetWidth(260)
  s:SetHeight(16)
  s:SetPoint("TOPLEFT", parent, "TOPLEFT", x, y)
  s:SetMinMaxValues(def[3], def[4])
  s:SetValueStep(def[5])
  s.key, s.label, s.step = def[1], def[2], def[5]
  getglobal(name .. "Low"):SetText(Format(def[3], def[5]))
  getglobal(name .. "High"):SetText(Format(def[4], def[5]))
  s:SetScript("OnValueChanged", function()
    UpdateSliderText(this)
    if WA.updating then return end
    local api = Api()
    if api then api.Set(this.key, Snap(this:GetValue(), this.step)) end
  end)
  table.insert(WA.sliders, s)
  return s
end

local function MakeCheck(parent, def, x, y)
  local name = "WowAtmosCheck" .. string.gsub(def[1], "%.", "_")
  local c = CreateFrame("CheckButton", name, parent, "UICheckButtonTemplate")
  c:SetWidth(24)
  c:SetHeight(24)
  c:SetPoint("TOPLEFT", parent, "TOPLEFT", x, y)
  getglobal(name .. "Text"):SetText(def[2])
  c.key = def[1]
  c:SetScript("OnClick", function()
    local api = Api()
    if api then api.Set(this.key, this:GetChecked() and 1 or 0) end
  end)
  table.insert(WA.checks, c)
  return c
end

local function MakeButton(parent, label, width, onClick)
  local b = CreateFrame("Button", nil, parent, "UIPanelButtonTemplate")
  b:SetWidth(width)
  b:SetHeight(22)
  b:SetText(label)
  b:SetScript("OnClick", onClick)
  return b
end

function WA.Refresh()
  local api = Api()
  if not api then return end
  WA.updating = true
  for _, s in ipairs(WA.sliders) do
    local v = api.Get(s.key)
    if v then s:SetValue(v) end
    UpdateSliderText(s)
  end
  for _, c in ipairs(WA.checks) do
    local v = api.Get(c.key)
    c:SetChecked(v and v ~= 0)
  end
  local dv = api.Get("debug.view") or 0
  WA.debugButton:SetText("Debug view: " .. (DEBUG_NAMES[dv] or dv))
  WA.updating = false
end

function WA.Build()
  local f = CreateFrame("Frame", "WowAtmosFrame", UIParent)
  f:SetWidth(920)
  f:SetHeight(820)
  f:SetPoint("CENTER", UIParent, "CENTER", 0, 0)
  f:SetFrameStrata("DIALOG")
  f:SetBackdrop({
    bgFile = "Interface\\DialogFrame\\UI-DialogBox-Background",
    edgeFile = "Interface\\DialogFrame\\UI-DialogBox-Border",
    tile = true, tileSize = 32, edgeSize = 32,
    insets = { left = 11, right = 12, top = 12, bottom = 11 },
  })
  f:EnableMouse(true)
  f:SetMovable(true)
  f:RegisterForDrag("LeftButton")
  f:SetScript("OnDragStart", function() this:StartMoving() end)
  f:SetScript("OnDragStop", function() this:StopMovingOrSizing() end)
  f:SetScript("OnShow", WA.Refresh)
  -- the debug view can also change from the Shift+F11 hotkey: keep the button label current
  f:SetScript("OnUpdate", function()
    this.tick = (this.tick or 0) + arg1
    if this.tick < 0.5 then return end
    this.tick = 0
    local api = Api()
    if api and WA.debugButton then
      local dv = api.Get("debug.view") or 0
      WA.debugButton:SetText("Debug view: " .. (DEBUG_NAMES[dv] or dv))
    end
  end)
  f:Hide()
  table.insert(UISpecialFrames, "WowAtmosFrame")  -- Escape closes it

  local title = f:CreateFontString(nil, "OVERLAY", "GameFontNormalLarge")
  title:SetPoint("TOP", f, "TOP", 0, -18)
  title:SetText("WowAtmos")

  local close = CreateFrame("Button", nil, f, "UIPanelCloseButton")
  close:SetPoint("TOPRIGHT", f, "TOPRIGHT", -6, -6)

  local x0, x1 = 30, 330
  local y = -50
  for i, def in ipairs(CHECKS) do
    MakeCheck(f, def, x0 + (i - 1) * 110, y)
  end

  WA.debugButton = MakeButton(f, "Debug view", 160, function()
    local api = Api()
    if not api then return end
    local v = math.mod((api.Get("debug.view") or 0) + 1, 6)
    api.Set("debug.view", v)
    WA.Refresh()
  end)
  WA.debugButton:SetPoint("TOPLEFT", f, "TOPLEFT", 700, y)

  y = -100
  for i, def in ipairs(SLIDERS_LEFT) do
    MakeSlider(f, def, x0, y - (i - 1) * 45)
  end
  for i, def in ipairs(SLIDERS_RIGHT) do
    MakeSlider(f, def, x1, y - (i - 1) * 45)
  end
  local yNoise = y - (table.getn(SLIDERS_RIGHT)) * 45
  for i, def in ipairs(SLIDERS_NOISE) do
    MakeSlider(f, def, x1, yNoise - (i - 1) * 45)
  end
  local x2 = 630
  for i, def in ipairs(SLIDERS_WATER) do
    MakeSlider(f, def, x2, y - (i - 1) * 45)
  end
  local yRays = y - (table.getn(SLIDERS_LEFT)) * 45
  for i, def in ipairs(SLIDERS_RAYS) do
    MakeSlider(f, def, x0, yRays - (i - 1) * 45)
  end

  local save = MakeButton(f, "Save", 100, function()
    local api = Api()
    if api and api.Save() then Print("saved to wowatmos.ini") else Print("could not save") end
  end)
  save:SetPoint("BOTTOMLEFT", f, "BOTTOMLEFT", 30, 20)

  local reload = MakeButton(f, "Reload ini", 100, function()
    local api = Api()
    if api then api.Reload() WA.Refresh() Print("reloaded wowatmos.ini") end
  end)
  reload:SetPoint("LEFT", save, "RIGHT", 10, 0)

  local defaults = MakeButton(f, "Defaults", 100, function()
    local api = Api()
    if api then api.Defaults() WA.Refresh() Print("defaults (not saved yet)") end
  end)
  defaults:SetPoint("LEFT", reload, "RIGHT", 10, 0)

  local hint = f:CreateFontString(nil, "OVERLAY", "GameFontDisableSmall")
  hint:SetPoint("BOTTOMRIGHT", f, "BOTTOMRIGHT", -30, 26)
  hint:SetText("Changes apply at once; Save writes wowatmos.ini")

  WA.frame = f
end

function WA.Toggle()
  if not Api() then
    Print("wowatmos.dll is not loaded (or not ready yet: try again in a second).")
    return
  end
  if not WA.frame then WA.Build() end
  if WA.frame:IsShown() then WA.frame:Hide() else WA.frame:Show() end
end

SLASH_WOWATMOS1 = "/watmos"
SLASH_WOWATMOS2 = "/wowatmos"
SlashCmdList["WOWATMOS"] = function(msg)
  WA.Toggle()
end
