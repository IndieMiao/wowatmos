-- Settings window for wowatmos.dll, grouped by feature, in pfUI's skin when
-- pfUI is loaded (Blizzard templates otherwise).
-- The DLL provides the global table WowAtmos (Get/Set/Save/Reload/Defaults);
-- this file must never overwrite it. Lua 5.0 / WoW 1.12 API.

local WA = {}
WA.widgets = {}   -- every slider and checkbox, for Refresh
WA.pages = {}
WA.updating = false

-- { key, label, min, max, step }
local GROUPS = {
  {
    name = "General",
    desc = "Master switch and how the effects behave indoors (caves and buildings, where the game draws no sky).",
    checks = { { "general.enabled", "All effects" } },
    sliders = {
      { "general.indoorAmount", "Effects kept indoors",   0,     1,     0.05 },
      { "general.indoorFade",   "Indoor fade (seconds)",  0,     5,     0.1 },
      { "fog.heightSmooth",     "Fog height follow (s)",  0,     10,    0.5 },
    },
  },
  {
    name = "Ground fog",
    desc = "Fog lying on the ground, thinning with height. Its base follows the ground under you.",
    checks = { { "fog.enabled", "Enabled" } },
    sliders = {
      { "fog.density",       "Density",                 0,     0.004, 0.00002 },
      { "fog.falloff",       "Height falloff",          0.002, 0.3,   0.002 },
      { "fog.heightOffset",  "Height (yards)",          -50,   100,   1 },
      { "fog.belowBase",     "Floor (yards below)",     0,     100,   1 },
      { "fog.startDistance", "Start distance",          0,     100,   1 },
      { "fog.maxOpacity",    "Max opacity",             0,     1,     0.01 },
      { "fog.maxDistance",   "Max distance",            100,   3000,  50 },
      { "fog.skyAmount",     "Sky fog (x max dist.)",   0,     1,     0.05 },
      { "fog.brightness",    "Brightness",              0,     2,     0.05 },
    },
  },
  {
    name = "Distance haze",
    desc = "A second, thin layer that barely thins with height: it builds up with distance on far terrain.",
    sliders = {
      { "fog2.density",      "Density",                 0,     0.002, 0.00001 },
      { "fog2.falloff",      "Height falloff",          0,     0.05,  0.0005 },
      { "fog2.heightOffset", "Height (yards)",          -100,  300,   5 },
    },
  },
  {
    name = "Fog patches",
    desc = "3D noise in the ground fog: thicker and thinner patches drifting on the wind, and a fog top that rises and sinks over large banks.",
    sliders = {
      { "fog.noiseAmount",    "Amount",                 0,     1,     0.05 },
      { "fog.noiseScale",     "Patch size (yards)",     5,     300,   5 },
      { "fog.noiseFlatten",   "Flatness",               0.5,   8,     0.25 },
      { "fog.noiseDetail",    "Detail",                 0,     1,     0.05 },
      { "fog.noiseContrast",  "Edge sharpness",         0,     1,     0.05 },
      { "fog.noiseHeight",    "Rolling top (yards)",    0,     60,    1 },
      { "fog.noiseDistance",  "Visible to (yards)",     50,    1500,  25 },
      { "fog.noiseHaze",      "Also in the haze",       0,     1,     0.05 },
      { "fog.noiseWindDir",   "Wind direction",         0,     360,   5 },
      { "fog.noiseWindSpeed", "Wind speed (yards/s)",   0,     20,    0.5 },
    },
  },
  {
    name = "Sun glow",
    desc = "The fog glowing toward the sun (or moon).",
    sliders = {
      { "fog.sunScatter",    "Strength",                0,     1,     0.01 },
      { "fog.sunG",          "Tightness",               0,     0.95,  0.01 },
    },
  },
  {
    name = "God rays",
    desc = "Light shafts from the sun past mountains, trees and buildings; they follow the sun off screen.",
    checks = { { "rays.enabled", "Enabled" } },
    sliders = {
      { "rays.intensity",    "Intensity",               0,     2,     0.05 },
      { "rays.length",       "Length",                  0.1,   1,     0.05 },
      { "rays.decay",        "Falloff",                 0.9,   0.999, 0.001 },
      { "rays.maxBrightness", "Max added light",       0.1,   1.5,   0.05 },
      { "sun.nightAmount",    "Rays / glow at night",  0,     1,     0.05 },
      { "rays.angle",        "Source angle (deg)",      5,     120,   1 },
    },
  },
  {
    name = "Unit shadows",
    desc = "Sun shadows of models: with 'All models' every opaque model casts (fences, crates, trees); off = only players, NPCs, creatures and mounts.",
    checks = { { "shadow.enabled", "Enabled" }, { "shadow.allModels", "All models cast (scenery too)" }, { "shadow.source", "Follow sky sun (off = game light)" }, { "shadow.hideBlobs", "Hide game blob shadows" }, { "shadow.blobFade", "...only in range" } },
    sliders = {
      { "shadow.strength",   "Strength",               0,     1,     0.05 },
      { "shadow.range",      "Range (yards)",          10,    200,   5 },
      { "shadow.maxUnits",   "Max units",              8,     256,   4 },
      { "shadow.softness",   "Softness (texels)",      0,     6,     0.25 },
      { "shadow.bias",       "Bias (yards)",           0,     0.5,   0.01 },
      { "shadow.reach",      "Reach below unit (yards)", 1,   20,    0.5 },
      { "shadow.minElevation", "Min sun height (deg)",   0,     80,    1 },
    },
  },
  {
    name = "Atmosphere",
    desc = "Aerial perspective: distant haze gets brighter and greyer, and the sky has a bright band at the horizon that matches the farthest mountains.",
    checks = {},
    sliders = {
      { "haze.horizonBrightness", "Far haze brightness",    0,     3,     0.05 },
      { "haze.distance",          "Haze distance (0=max)",  0,     3000,  50 },
      { "haze.desaturate",        "Far haze greying",       0,     1,     0.05 },
      { "haze.horizonSky",        "Horizon band in sky",    0,     1,     0.05 },
      { "haze.horizonWidth",      "Horizon band (degrees)", 1,     40,    0.5 },
      { "haze.horizonGround",     "Band on far ground/water", 0,   1,     0.05 },
      { "haze.groundDistance",    "Band full at (yards)",   100,   2000,  50 },
    },
  },
  {
    name = "Ambient occlusion",
    desc = "GTAO: soft contact darkening in corners, under eaves, between rocks and around feet. Debug view 7 shows it alone.",
    checks = { { "ao.enabled", "Enabled" } },
    sliders = {
      { "ao.strength",   "Strength",               0,     1,     0.05 },
      { "ao.radius",     "Radius (yards)",         0.25,  6,     0.25 },
      { "ao.power",      "Contrast",               0.5,   3,     0.1 },
      { "ao.distance",   "Fade distance (yards)",  30,    400,   10 },
      { "ao.maxPixels",  "Max screen radius (px)", 50,    600,   10 },
      { "ao.blurDepth",  "Blur depth tolerance",   0.01,  0.2,   0.005 },
    },
  },
  {
    name = "Global illumination",
    desc = "Cheap GI on top of the AO: multi-bounce (creases keep the surface colour) and hemisphere ambient (sky light on open surfaces, warm sunlit-ground bounce underneath). Debug view 8 shows the added light.",
    checks = { { "gi.multiBounce", "Multi-bounce AO" } },
    sliders = {
      { "gi.ambient",      "Hemisphere ambient",     0,     2,     0.05 },
      { "gi.sky",          "Sky light",              0,     3,     0.05 },
      { "gi.groundAlbedo", "Ground bounce",          0,     1,     0.05 },
    },
  },
  {
    name = "Glow",
    desc = "Bloom: bright parts of the frame - sun, bright sky, spell effects, lights - glow into their surroundings. Debug view 9 shows the glow alone.",
    checks = { { "glow.enabled", "Enabled" }, { "glow.beforeFog", "From the frame before the fog" } },
    sliders = {
      { "glow.threshold", "Threshold",              0,     1,     0.01 },
      { "glow.intensity", "Intensity",              0,     2,     0.05 },
      { "glow.radius",    "Radius",                 0,     1,     0.05 },
      { "glow.sky",       "Sky glow",               0,     1,     0.05 },
    },
  },
  {
    name = "Color grading",
    desc = "Last pass over the world (the UI stays as is). The game's frame has 8 bits per channel (no HDR): the highlight roll-off softens blown-out whites instead of clipping them.",
    checks = { { "grade.enabled", "Enabled" } },
    sliders = {
      { "grade.exposure",    "Exposure (EV)",          -2,    2,     0.05 },
      { "grade.highlights",  "Highlight roll-off",     0,     1,     0.05 },
      { "grade.shoulder",    "Roll-off start",         0.3,   0.95,  0.01 },
      { "grade.contrast",    "Contrast",               0.5,   2,     0.05 },
      { "grade.saturation",  "Saturation",             0,     2,     0.05 },
      { "grade.temperature", "Temperature (cool/warm)", -1,   1,     0.05 },
    },
  },
  {
    name = "Water",
    desc = "Reflections, ripples and depth tint on water surfaces.",
    checks = { { "water.enabled", "Enabled" } },
    sliders = {
      { "water.reflection",   "Reflection",             0,     1,     0.05 },
      { "water.ripple",       "Ripples",                0,     1,     0.05 },
      { "water.rippleSize",   "Ripple size (yards)",    0.5,   20,    0.5 },
      { "water.rippleSpeed",  "Ripple speed",           0,     1,     0.01 },
      { "water.depthDensity", "Underwater depth fog",   0,     1,     0.01 },
      { "water.reflectivity", "Reflectivity (look down)", 0,   0.5,   0.01 },
      { "water.reflectionBrightness", "Reflection colour", 0,   2,     0.05 },
      { "water.deepFade",     "Deep water haze (far)",  0,     1,     0.05 },
      { "water.ssrDistance",  "Reflection distance",    20,    400,   10 },
    },
  },
  {
    name = "Water glints",
    desc = "The sun and moon reflected on the water.",
    checks = { { "water.highlightEnabled", "Enabled" }, { "water.glintSource", "Follow sky sun (off = game light)" } },
    sliders = {
      { "water.highlight",             "Strength",               0,   5,    0.1 },
      { "water.shininess",             "Sharpness",              20,  2000, 20 },
      { "water.highlightRipple",       "Sun path width",         0,   1,    0.05 },
      { "water.highlightFresnel",      "By view angle",          0,   1,    0.05 },
      { "water.highlightFresnelPower", "View angle curve",       1,   8,    0.25 },
      { "water.highlightGrazingBoost", "Boost at flat views",    1,   6,    0.1 },
    },
  },
}

local DEBUG_NAMES = { [0] = "off", "depth", "world grid", "fog opacity", "sun glow", "god rays", "water reflection" }

-- ------------------------------------------------------------------ helpers
local function Print(msg)
  DEFAULT_CHAT_FRAME:AddMessage("|cff7fbfffWowAtmos|r: " .. msg)
end

local function Api()
  if type(WowAtmos) == "table" and WowAtmos.Get then return WowAtmos end
  return nil
end

local function Skin()
  if pfUI and pfUI.api and pfUI.api.CreateBackdrop then return pfUI.api end
  return nil
end

local function Format(v, step)
  if step >= 1 then return string.format("%d", v) end
  if step >= 0.01 then return string.format("%.2f", v) end
  if step >= 0.001 then return string.format("%.3f", v) end
  if step >= 0.0001 then return string.format("%.4f", v) end
  return string.format("%.5f", v)
end

local function Snap(v, step)
  return math.floor(v / step + 0.5) * step
end

local function Font(fs, size)
  if pfUI and pfUI.font_default then fs:SetFont(pfUI.font_default, size, "OUTLINE") end
end

local function Backdrop(f, transparent)
  local api = Skin()
  if api then
    api.CreateBackdrop(f, nil, true, transparent and .75 or nil)
    if api.CreateBackdropShadow then api.CreateBackdropShadow(f) end
  else
    f:SetBackdrop({
      bgFile = "Interface\\DialogFrame\\UI-DialogBox-Background",
      edgeFile = "Interface\\DialogFrame\\UI-DialogBox-Border",
      tile = true, tileSize = 32, edgeSize = 32,
      insets = { left = 11, right = 12, top = 12, bottom = 11 },
    })
  end
end

local function MakeButton(parent, label, width, onClick)
  local b = CreateFrame("Button", nil, parent, "UIPanelButtonTemplate")
  b:SetWidth(width)
  b:SetHeight(22)
  b:SetText(label)
  b:SetScript("OnClick", onClick)
  local api = Skin()
  if api and api.SkinButton then api.SkinButton(b) end
  return b
end

-- ------------------------------------------------------------------ widgets
local function UpdateSliderText(s)
  s.title:SetText(s.label .. ":  |cffffffff" .. Format(s:GetValue(), s.step) .. "|r")
end

local function MakeSlider(parent, def)
  local name = "WowAtmosSlider" .. string.gsub(def[1], "%.", "_")
  local s = CreateFrame("Slider", name, parent, "OptionsSliderTemplate")
  s:SetWidth(240)
  s:SetHeight(16)
  s:SetMinMaxValues(def[3], def[4])
  s:SetValueStep(def[5])
  s.key, s.label, s.step = def[1], def[2], def[5]
  s.title = getglobal(name .. "Text")
  getglobal(name .. "Low"):SetText(Format(def[3], def[5]))
  getglobal(name .. "High"):SetText(Format(def[4], def[5]))
  local api = Skin()
  if api and api.SkinSlider then
    api.SkinSlider(s)
    Font(s.title, 12)
    Font(getglobal(name .. "Low"), 10)
    Font(getglobal(name .. "High"), 10)
  end
  s:SetScript("OnValueChanged", function()
    UpdateSliderText(this)
    if WA.updating then return end
    local a = Api()
    if a then a.Set(this.key, Snap(this:GetValue(), this.step)) end
  end)
  s.kind = "slider"
  table.insert(WA.widgets, s)
  return s
end

local function MakeCheck(parent, def)
  local name = "WowAtmosCheck" .. string.gsub(def[1], "%.", "_")
  local c = CreateFrame("CheckButton", name, parent, "UICheckButtonTemplate")
  c:SetWidth(22)
  c:SetHeight(22)
  local text = getglobal(name .. "Text")
  text:SetText(def[2])
  local api = Skin()
  if api and api.SkinCheckbox then
    api.SkinCheckbox(c, 16)
    Font(text, 12)
  end
  c.key = def[1]
  c:SetScript("OnClick", function()
    local a = Api()
    if a then a.Set(this.key, this:GetChecked() and 1 or 0) end
  end)
  c.kind = "check"
  table.insert(WA.widgets, c)
  return c
end

-- ------------------------------------------------------------------ pages
local function BuildPage(parent, group)
  local page = CreateFrame("Frame", nil, parent)
  page:SetAllPoints(parent)
  page:Hide()

  local title = page:CreateFontString(nil, "OVERLAY", "GameFontNormalLarge")
  title:SetPoint("TOPLEFT", page, "TOPLEFT", 16, -12)
  title:SetText(group.name)
  Font(title, 16)

  local desc = page:CreateFontString(nil, "OVERLAY", "GameFontHighlightSmall")
  desc:SetPoint("TOPLEFT", title, "BOTTOMLEFT", 0, -6)
  desc:SetWidth(520)
  desc:SetJustifyH("LEFT")
  desc:SetText(group.desc)
  Font(desc, 11)

  local y = -60
  if group.checks then
    -- two per row, like the sliders (long labels ran into each other)
    local n = 0
    for i, def in ipairs(group.checks) do
      local c = MakeCheck(page, def)
      c:SetPoint("TOPLEFT", page, "TOPLEFT", 16 + math.mod(i - 1, 2) * 272, y - math.floor((i - 1) / 2) * 26)
      n = i
    end
    if n > 0 then y = y - 10 - math.ceil(n / 2) * 26 end
  end

  for i, def in ipairs(group.sliders) do
    local s = MakeSlider(page, def)
    local col = math.mod(i - 1, 2)
    local row = math.floor((i - 1) / 2)
    s:SetPoint("TOPLEFT", page, "TOPLEFT", 24 + col * 272, y - 16 - row * 56)
  end
  return page
end

function WA.Refresh()
  local api = Api()
  if not api then return end
  WA.updating = true
  for _, w in ipairs(WA.widgets) do
    local v = api.Get(w.key)
    if w.kind == "slider" then
      if v then w:SetValue(v) end
      UpdateSliderText(w)
    else
      w:SetChecked(v and v ~= 0)
    end
  end
  WA.updating = false
  WA.UpdateDebugLabel()
end

function WA.UpdateDebugLabel()
  local api = Api()
  if api and WA.debugButton then
    local dv = api.Get("debug.view") or 0
    WA.debugButton:SetText("Debug view: " .. (DEBUG_NAMES[dv] or dv))
  end
end

function WA.ShowPage(i)
  for j, p in ipairs(WA.pages) do
    if j == i then p:Show() else p:Hide() end
    local b = WA.tabs[j]
    if b then
      local fs = b:GetFontString()
      -- pfUI's button highlight leaves "locked" buttons alone, so the
      -- selected one keeps its gold border while the mouse moves over it
      local border = b.backdrop or b
      if j == i then
        fs:SetTextColor(1, .82, 0)
        b.locked = true
        if border.SetBackdropBorderColor then border:SetBackdropBorderColor(1, .82, 0, 1) end
      else
        fs:SetTextColor(.8, .8, .8)
        b.locked = nil
        if border.SetBackdropBorderColor and pfUI and pfUI.cache and pfUI.cache.er then
          border:SetBackdropBorderColor(pfUI.cache.er, pfUI.cache.eg, pfUI.cache.eb, pfUI.cache.ea)
        end
      end
    end
  end
  WA.current = i
end

function WA.Build()
  local skinned = Skin() ~= nil
  local f = CreateFrame("Frame", "WowAtmosFrame", UIParent)
  f:SetWidth(740)
  f:SetHeight(500)
  f:SetPoint("CENTER", UIParent, "CENTER", 0, 0)
  f:SetFrameStrata("DIALOG")
  Backdrop(f)
  f:EnableMouse(true)
  f:SetMovable(true)
  f:RegisterForDrag("LeftButton")
  f:SetScript("OnDragStart", function() this:StartMoving() end)
  f:SetScript("OnDragStop", function() this:StopMovingOrSizing() end)
  f:SetScript("OnShow", WA.Refresh)
  f:SetScript("OnUpdate", function()
    -- the debug view can also change from the Shift+F11 hotkey
    this.tick = (this.tick or 0) + arg1
    if this.tick < 0.5 then return end
    this.tick = 0
    WA.UpdateDebugLabel()
  end)
  f:Hide()
  table.insert(UISpecialFrames, "WowAtmosFrame")  -- Escape closes it

  local title = f:CreateFontString(nil, "OVERLAY", "GameFontNormal")
  title:SetPoint("TOPLEFT", f, "TOPLEFT", 14, -10)
  title:SetText("|cff7fbfffWow|rAtmos")
  Font(title, 14)

  local close = CreateFrame("Button", nil, f, "UIPanelCloseButton")
  close:SetPoint("TOPRIGHT", f, "TOPRIGHT", -4, -4)
  if skinned and pfUI.api.SkinCloseButton then
    pfUI.api.SkinCloseButton(close, f.backdrop or f, -6, -6)
  end

  -- left: one button per feature
  local nav = CreateFrame("Frame", nil, f)
  nav:SetPoint("TOPLEFT", f, "TOPLEFT", 12, -34)
  nav:SetWidth(140)
  nav:SetHeight(410)
  if skinned then Backdrop(nav, true) end

  -- right: the page
  local content = CreateFrame("Frame", nil, f)
  content:SetPoint("TOPLEFT", nav, "TOPRIGHT", 10, 0)
  content:SetPoint("BOTTOMRIGHT", f, "BOTTOMRIGHT", -12, 46)
  if skinned then Backdrop(content, true) end

  WA.tabs = {}
  for i, group in ipairs(GROUPS) do
    local idx = i
    local b = MakeButton(nav, group.name, 124, function() WA.ShowPage(idx) end)
    b:SetHeight(24)
    b:SetPoint("TOP", nav, "TOP", 0, -8 - (i - 1) * 30)
    WA.tabs[i] = b
    WA.pages[i] = BuildPage(content, group)
  end

  -- bottom bar
  local save = MakeButton(f, "Save", 90, function()
    local api = Api()
    if api and api.Save() then Print("saved to wowatmos.ini") else Print("could not save") end
  end)
  save:SetPoint("BOTTOMLEFT", f, "BOTTOMLEFT", 12, 14)

  local reload = MakeButton(f, "Reload ini", 90, function()
    local api = Api()
    if api then api.Reload() WA.Refresh() Print("reloaded wowatmos.ini") end
  end)
  reload:SetPoint("LEFT", save, "RIGHT", 8, 0)

  local defaults = MakeButton(f, "Defaults", 90, function()
    local api = Api()
    if api then api.Defaults() WA.Refresh() Print("defaults (not saved yet)") end
  end)
  defaults:SetPoint("LEFT", reload, "RIGHT", 8, 0)

  WA.debugButton = MakeButton(f, "Debug view", 170, function()
    local api = Api()
    if not api then return end
    api.Set("debug.view", math.mod((api.Get("debug.view") or 0) + 1, 7))
    WA.UpdateDebugLabel()
  end)
  WA.debugButton:SetPoint("BOTTOMRIGHT", f, "BOTTOMRIGHT", -12, 14)

  local hint = f:CreateFontString(nil, "OVERLAY", "GameFontDisableSmall")
  hint:SetPoint("RIGHT", WA.debugButton, "LEFT", -12, 0)
  hint:SetText("Changes apply at once; Save writes wowatmos.ini")
  Font(hint, 10)

  WA.frame = f
  WA.ShowPage(1)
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
