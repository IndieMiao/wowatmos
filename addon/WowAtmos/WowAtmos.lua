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
    checks = { { "shadow.enabled", "Enabled" }, { "shadow.allModels", "All models cast (scenery too)" }, { "shadow.source", "Follow sky sun (off = game light)" }, { "shadow.hideBlobs", "Hide game blob shadows" }, { "shadow.blobFade", "...only in range" }, { "shadow.cascade", "Sharper near you (experimental)" } },
    -- { key, label, { { value, text }, ... } }: shadow map 1024 / 2048 / 4096 texels
    choices = { { "shadow.size", "Shadow quality", { { 1024, "Low" }, { 2048, "Medium" }, { 4096, "High" } } } },
    sliders = {
      { "shadow.strength",   "Strength",               0,     1,     0.05 },
      { "shadow.range",      "Range (yards)",          10,    200,   5 },
      { "shadow.maxUnits",   "Max units",              8,     256,   4 },
      { "shadow.softness",   "Softness (texels)",      0,     6,     0.25 },
      { "shadow.nearRange",  "Near map range (yards)", 5,     40,    1 },
      { "shadow.bias",       "Bias (yards)",           0,     0.5,   0.01 },
      { "shadow.reach",      "Reach below unit (yards)", 1,   20,    0.5 },
      { "shadow.sceneryReach", "Scenery shadow length (yards)", 5, 150, 5 },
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
      { "haze.horizonGround",     "Band on far water", 0,   1,     0.05 },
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

-- The simple page (default mode): per feature its switch and one strength.
-- { name, check = key (optional), slider = { key, label, min, max, step } (optional), extra = { key, label } (optional) }
local SIMPLE = {
  { name = "Ground fog",          check = "fog.enabled",            slider = { "fog.density",      "Density",    0, 0.004, 0.00002 } },
  { name = "Distance haze",                                         slider = { "fog2.density",     "Density",    0, 0.002, 0.00001 } },
  { name = "Fog patches",                                           slider = { "fog.noiseAmount",  "Amount",     0, 1,     0.05 } },
  { name = "Sun glow",                                              slider = { "fog.sunScatter",   "Strength",   0, 1,     0.01 } },
  { name = "God rays",            check = "rays.enabled",           slider = { "rays.intensity",   "Intensity",  0, 2,     0.05 } },
  { name = "Unit shadows",        check = "shadow.enabled",         slider = { "shadow.strength",  "Strength",   0, 1,     0.05 },
    extra = { "shadow.allModels", "Scenery too" } },
  { name = "Ambient occlusion",   check = "ao.enabled",             slider = { "ao.strength",      "Strength",   0, 1,     0.05 } },
  { name = "Global illumination",                                   slider = { "gi.ambient",       "Strength",   0, 2,     0.05 } },
  { name = "Glow",                check = "glow.enabled",           slider = { "glow.intensity",   "Intensity",  0, 2,     0.05 } },
  { name = "Water",               check = "water.enabled",          slider = { "water.reflection", "Reflection", 0, 1,     0.05 } },
  { name = "Water glints",        check = "water.highlightEnabled", slider = { "water.highlight",  "Strength",   0, 5,     0.1 } },
  { name = "Color grading",       check = "grade.enabled" },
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

-- A selected button keeps a gold border and text (pfUI's mouse-over highlight
-- leaves "locked" buttons alone); unselected goes back to the normal border,
-- which pfUI keeps on the button (rr, rg, rb, ra from SetHighlight).
local function SetSelected(b, on)
  local fs = b:GetFontString()
  local border = b.backdrop or b
  if on then
    fs:SetTextColor(1, .82, 0)
    b.locked = true
    if border.SetBackdropBorderColor then border:SetBackdropBorderColor(1, .82, 0, 1) end
  else
    fs:SetTextColor(.8, .8, .8)
    b.locked = nil
    if border.SetBackdropBorderColor and b.rr then border:SetBackdropBorderColor(b.rr, b.rg, b.rb, b.ra or 1) end
  end
end

-- ------------------------------------------------------------------ widgets
local function UpdateSliderText(s)
  s.title:SetText(s.label .. ":  |cffffffff" .. Format(s:GetValue(), s.step) .. "|r")
end

-- `prefix` keeps the global names apart when one setting has a widget on both
-- the simple and an advanced page
local function MakeSlider(parent, def, prefix)
  local name = "WowAtmos" .. (prefix or "") .. "Slider" .. string.gsub(def[1], "%.", "_")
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

local function MakeCheck(parent, def, prefix)
  local name = "WowAtmos" .. (prefix or "") .. "Check" .. string.gsub(def[1], "%.", "_")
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

-- A row of buttons for one setting, one value each (def: key, label, options)
local function MakeChoice(parent, def)
  local box = CreateFrame("Frame", nil, parent)
  box:SetWidth(330)
  box:SetHeight(22)
  local label = box:CreateFontString(nil, "OVERLAY", "GameFontNormalSmall")
  label:SetPoint("LEFT", box, "LEFT", 0, 0)
  label:SetText(def[2])
  Font(label, 12)
  box.key, box.kind, box.buttons = def[1], "choice", {}
  for i, opt in ipairs(def[3]) do
    local value = opt[1]
    local b = MakeButton(box, opt[2], 64, function()
      local a = Api()
      if a then a.Set(box.key, value) end
      WA.Refresh()  -- (the same choice may be on both the simple and an advanced page)
    end)
    b:SetHeight(20)
    b.value = value
    if i == 1 then
      b:SetPoint("LEFT", label, "RIGHT", 10, 0)
    else
      b:SetPoint("LEFT", box.buttons[i - 1], "RIGHT", 4, 0)
    end
    box.buttons[i] = b
  end
  table.insert(WA.widgets, box)
  return box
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
  if group.choices then
    for _, def in ipairs(group.choices) do
      local ch = MakeChoice(page, def)
      ch:SetPoint("TOPLEFT", page, "TOPLEFT", 20, y)
      y = y - 32
    end
  end

  for i, def in ipairs(group.sliders) do
    local s = MakeSlider(page, def)
    local col = math.mod(i - 1, 2)
    local row = math.floor((i - 1) / 2)
    s:SetPoint("TOPLEFT", page, "TOPLEFT", 24 + col * 272, y - 16 - row * 56)
  end
  return page
end

-- The simple page: the master switch, then per feature its switch and one
-- strength, two columns (no min/max labels under the sliders: room for all).
local function BuildSimple(parent)
  local page = CreateFrame("Frame", nil, parent)
  page:SetAllPoints(parent)

  local master = MakeCheck(page, { "general.enabled", "All effects" }, "Simple")
  master:SetPoint("TOPLEFT", page, "TOPLEFT", 16, -12)

  local quality = MakeChoice(page, { "shadow.size", "Shadow quality", { { 1024, "Low" }, { 2048, "Medium" }, { 4096, "High" } } })
  quality:SetPoint("TOPLEFT", page, "TOPLEFT", 366, -12)

  for i, def in ipairs(SIMPLE) do
    local x = 16 + math.mod(i - 1, 2) * 350
    local y = -48 - math.floor((i - 1) / 2) * 62
    if def.check then
      local c = MakeCheck(page, { def.check, def.name }, "Simple")
      c:SetPoint("TOPLEFT", page, "TOPLEFT", x, y)
    else
      local fs = page:CreateFontString(nil, "OVERLAY", "GameFontNormalSmall")
      fs:SetPoint("TOPLEFT", page, "TOPLEFT", x + 26, y - 5)
      fs:SetText(def.name)
      Font(fs, 12)
    end
    if def.extra then
      local e = MakeCheck(page, def.extra, "Simple")
      e:SetPoint("TOPLEFT", page, "TOPLEFT", x + 170, y)
    end
    if def.slider then
      local s = MakeSlider(page, def.slider, "Simple")
      s:SetWidth(300)
      s:SetPoint("TOPLEFT", page, "TOPLEFT", x + 8, y - 36)
      getglobal(s:GetName() .. "Low"):Hide()
      getglobal(s:GetName() .. "High"):Hide()
    end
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
    elseif w.kind == "choice" then
      for _, b in ipairs(w.buttons) do SetSelected(b, v ~= nil and math.abs(v - b.value) < 0.5) end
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
    if WA.tabs[j] then SetSelected(WA.tabs[j], j == i) end
  end
  WA.current = i
end

-- Simple mode (default): one page with the main switches and strengths.
-- Advanced: every setting by feature, ini reload and the debug views.
function WA.SetMode(advanced)
  WA.advanced = advanced and true or false
  if type(WowAtmosUIDB) ~= "table" then WowAtmosUIDB = {} end
  WowAtmosUIDB.advanced = WA.advanced
  if WA.advanced then
    WA.simple:Hide()
    WA.nav:Show()
    WA.content:Show()
    WA.reloadButton:Show()
    WA.debugButton:Show()
    WA.modeText:SetText("simple")
    WA.hint:ClearAllPoints()
    WA.hint:SetPoint("LEFT", WA.reloadButton, "RIGHT", 12, 0)
  else
    WA.nav:Hide()
    WA.content:Hide()
    WA.reloadButton:Hide()
    WA.debugButton:Hide()
    WA.simple:Show()
    WA.modeText:SetText("advanced")
    WA.hint:ClearAllPoints()
    WA.hint:SetPoint("LEFT", WA.defaultsButton, "RIGHT", 12, 0)
  end
  WA.Refresh()  -- the same setting may have a widget in both modes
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

  -- mode switch: a small grey link next to the close button
  local mode = CreateFrame("Button", nil, f)
  mode:SetWidth(80)
  mode:SetHeight(16)
  mode:SetPoint("TOPRIGHT", f, "TOPRIGHT", -34, -9)
  WA.modeText = mode:CreateFontString(nil, "OVERLAY", "GameFontDisableSmall")
  WA.modeText:SetAllPoints(mode)
  WA.modeText:SetJustifyH("RIGHT")
  Font(WA.modeText, 10)
  WA.modeText:SetTextColor(.5, .5, .5)
  mode:SetScript("OnEnter", function() WA.modeText:SetTextColor(1, .82, 0) end)
  mode:SetScript("OnLeave", function() WA.modeText:SetTextColor(.5, .5, .5) end)
  mode:SetScript("OnClick", function() WA.SetMode(not WA.advanced) end)

  -- simple mode: the whole area below the title
  local simple = CreateFrame("Frame", nil, f)
  simple:SetPoint("TOPLEFT", f, "TOPLEFT", 12, -34)
  simple:SetPoint("BOTTOMRIGHT", f, "BOTTOMRIGHT", -12, 46)
  if skinned then Backdrop(simple, true) end
  BuildSimple(simple)
  WA.simple = simple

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
  WA.nav, WA.content = nav, content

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

  local defaults = MakeButton(f, "Defaults", 90, function()
    local api = Api()
    if api then api.Defaults() WA.Refresh() Print("defaults (not saved yet)") end
  end)
  defaults:SetPoint("LEFT", save, "RIGHT", 8, 0)

  -- (advanced mode only)
  local reload = MakeButton(f, "Reload ini", 90, function()
    local api = Api()
    if api then api.Reload() WA.Refresh() Print("reloaded wowatmos.ini") end
  end)
  reload:SetPoint("LEFT", defaults, "RIGHT", 8, 0)
  WA.reloadButton = reload

  WA.debugButton = MakeButton(f, "Debug view", 170, function()
    local api = Api()
    if not api then return end
    api.Set("debug.view", math.mod((api.Get("debug.view") or 0) + 1, 7))
    WA.UpdateDebugLabel()
  end)
  WA.debugButton:SetPoint("BOTTOMRIGHT", f, "BOTTOMRIGHT", -12, 14)

  local hint = f:CreateFontString(nil, "OVERLAY", "GameFontDisableSmall")
  hint:SetText("Changes apply at once; Save writes wowatmos.ini")
  Font(hint, 10)
  WA.hint, WA.defaultsButton = hint, defaults

  WA.frame = f
  WA.ShowPage(1)
  WA.SetMode(type(WowAtmosUIDB) == "table" and WowAtmosUIDB.advanced)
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
