-----------------------------------------------------------------------------------------------
-- kompleteKontrolM32.lua
--
-- Native Instruments Komplete Kontrol M32 on a standalone MPC.
--
-- The M32's 8 knobs have 4 pages, switched on the keyboard with < (M) and > (S). Each page sends
-- its own 8 CCs on MIDI channel 1:
--   page 1: CC 14-21    Q-Link banks 1 and 2 (knobs 1-4 and 5-8)
--   page 2: CC 22-29    Q-Link banks 3 and 4
--   page 3: CC 102-109  Mixer: the volumes of the 8 tracks in the group of 8 that holds the
--                       current track (tracks 1-8, 9-16, ...)
--   page 4: CC 110-117  Perform: Track, Preset, Volume, Pan, Send 1, Send 2, Swing, Bar
--
-- Keys, the pitch and mod strips and the pedal are left alone, so they play MPC tracks as normal.
-- The M32's knobs send Absolute values (0-127) by default, and each one stops sending at either
-- end. Setting them to Relative in Komplete Kontrol's MIDI Assignment Editor removes those stops.
-- The script tells the two apart from the values themselves, so either setting works with no
-- change here (see knobModeFrom below).
--
-- The M32's buttons and 4-D encoder use USB HID, which a script cannot read. On load this script
-- starts m32helper (in the same folder as this script), a separate program that turns them into MIDI on a port called
-- "M32 Controls"; kompleteKontrolM32Controls.lua handles that port.
-----------------------------------------------------------------------------------------------

----------------------------------------- CONSTANTS -------------------------------------------

local deviceName = "kompleteKontrolM32";   -- must match the file name; also the listener id

local knobChannel = 0;                     -- channels are zero-based: 0 is MIDI channel 1

-- Relative knobs send 1-63 for steps up and 65-127 for steps down (127 = one step down), so
-- their values sit near either end. Absolute knobs send their position and change by a few
-- per message.
local relativeLimit = 15;                  -- largest step a Relative message is taken to hold
local absoluteJumpLimit = 32;              -- largest change between two Absolute messages

-- Q-Link index for each knob on pages 1 and 2, left to right. The MPC numbers its Q-Links in
-- rows from the bottom, and each bank is one column, so bank 1 from top to bottom is 12, 8, 4, 0.
local qlinkPages = {
    { ccs = { 14, 15, 16, 17, 18, 19, 20, 21 }, qlinks = { 12, 8, 4, 0, 13, 9, 5, 1 } },
    { ccs = { 22, 23, 24, 25, 26, 27, 28, 29 }, qlinks = { 14, 10, 6, 2, 15, 11, 7, 3 } },
};

-- Page 3: Mixer.
local mixerFirstCC = 102;
local mixerTracks = 8;

-- Page 4: Perform, knobs 1-8.
local trackCC = 110;
local presetCC = 111;
local volumeCC = 112;
local panCC = 113;
local send1CC = 114;
local send2CC = 115;
local swingCC = 116;
local barCC = 117;

local scriptFirstCC = 102;
local scriptLastCC = 117;

local faderStep = 1 / 127;                 -- volume, pan and send change per knob step
local swingStep = 0.04;                    -- 1% on the MPC's swing scale (50-75%)

-- Loading this library starts m32helper once. It sits in the same folder as this script, so the
-- folder can have any name and live anywhere inside Devices. Set useHelper to false to run
-- without the helper.
local useHelper = true;
-- One launcher per MPC generation; the MPC loads only the one built for it.
local helperLaunchers = {
    "libm32launch.so",                     -- Gen 1 MPCs (32-bit)
    "libm32launch64.so",                   -- Gen 2 MPCs (64-bit)
};

-- The folder this script runs from, or nil if Lua cannot tell.
local scriptSource = (function()
    -- Level 1 is the function passed to pcall, which lives in the script file.
    local ok, info = pcall(function() return debug.getinfo(1, "S"); end);
    if ok and info ~= nil then
        return info.source;
    end
    return nil;
end)();
local scriptFolder = nil;
if type(scriptSource) == "string" then
    scriptFolder = scriptSource:gsub("^@", ""):match("^(.*)/[^/]*$");
end

------------------------------------- SHARED VARIABLES ----------------------------------------

local lastValue = {};                      -- cc -> last value received
local qlinkForCC = {};                     -- cc -> Q-Link index
local knobsAreRelative = false;            -- what the knobs were last seen sending
local mixerBase = 0;                       -- first track index of the Mixer page

----------------------------------------- FUNCTIONS -------------------------------------------

local function resetState()
    lastValue = {};
    qlinkForCC = {};
    mixerBase = 0;
end

-- Decide from one message whether the knobs send Relative or Absolute values. Returns true for
-- Relative, false for Absolute, nil when this message cannot tell.
--   Absolute: 0, or any value too far from either end to be a Relative step.
--   Relative: the same value twice in a row (an Absolute knob only sends when it moves), or a
--             jump no Absolute knob makes (1 straight to 127 when turned the other way).
local function knobModeFrom(value, previous)
    if value == 0 or (value > relativeLimit and value < 128 - relativeLimit) then
        return false;
    end
    if previous ~= nil and (value == previous or math.abs(value - previous) > absoluteJumpLimit) then
        return true;
    end
    return nil;
end

-- Turn a knob message into a signed number of steps.
local function stepsFrom(cc, value)
    local previous = lastValue[cc];
    lastValue[cc] = value;

    local relative = knobModeFrom(value, previous);
    if relative ~= nil and relative ~= knobsAreRelative then
        knobsAreRelative = relative;
        mpc.ui.ShowTUIFeedback("M32 knobs", relative and "Relative" or "Absolute");
    end

    if knobsAreRelative then
        if value >= 1 and value <= 63 then
            return value;
        elseif value >= 65 then
            return value - 128;
        end
        return 0;
    end

    -- Absolute: move by the change. The first message from a knob only sets where it is, and a
    -- jump too large for a real turn is ignored rather than sent to a Q-Link.
    if previous == nil then
        return 0;
    end
    local steps = value - previous;
    if math.abs(steps) > absoluteJumpLimit then
        return 0;
    end
    return steps;
end

local function clamp(value, low, high)
    if value < low then
        return low;
    elseif value > high then
        return high;
    end
    return value;
end

local function show(primary, secondary)
    mpc.ui.ShowTUIFeedback(primary, secondary);
end

local function dbText(db)
    if db <= -100 then
        return "-inf dB";
    end
    return string.format("%.1f dB", db);
end

local function percentText(value)
    return string.format("%d%%", math.floor(value * 100 + 0.5));
end

local function panText(pan)
    local amount = math.floor((pan - 0.5) * 200 + 0.5);
    if amount == 0 then
        return "C";
    elseif amount < 0 then
        return "L" .. -amount;
    end
    return "R" .. amount;
end

-- The current track as a normal track index, or nil when a master track is selected.
local function currentNormalTrack()
    local index = mpc.tracks.currentTrack.Index.value;
    if index < mpc.tracks.normalTracks.Count.value then
        return index;
    end
    return nil;
end

local function handleMixer(knob, steps)
    local current = currentNormalTrack();
    if current ~= nil then
        mixerBase = (current // mixerTracks) * mixerTracks;
    end

    local index = mixerBase + knob;
    if index >= mpc.tracks.normalTracks.Count.value then
        show("Mixer", "no track " .. (index + 1));
        return;
    end
    local track = mpc.tracks.normalTracks[index];
    track.Volume.value = clamp(track.Volume.value + steps * faderStep, 0, 1);
    show(track.Name.value, "Volume " .. dbText(track.VolumeDB.value));
end

-- Run the change only if a normal track is selected; returns that track.
local function currentTrackOrWarn(what)
    local index = currentNormalTrack();
    if index == nil then
        show(what, "select a normal track");
        return nil;
    end
    return mpc.tracks.normalTracks[index];
end

local function handlePerform(cc, steps)
    local current = mpc.tracks.currentTrack;

    if cc == trackCC then
        for _ = 1, math.abs(steps) do
            if steps > 0 then current.Next() else current.Previous() end
        end
        show("Track", current.Name.value);

    elseif cc == presetCC then
        if current.Type.value ~= "Plugin" then
            show("Preset", "not a plugin track");
            return;
        end
        for _ = 1, math.abs(steps) do
            if steps > 0 then current.NextPluginPreset() else current.PrevPluginPreset() end
        end
        show(current.Name.value, current.PluginPresetName.value);

    elseif cc == volumeCC then
        current.Volume.value = clamp(current.Volume.value + steps * faderStep, 0, 1);
        show(current.Name.value, "Volume " .. dbText(current.VolumeDB.value));

    elseif cc == panCC then
        local track = currentTrackOrWarn("Pan");
        if track ~= nil then
            track.Pan.value = clamp(track.Pan.value + steps * faderStep, 0, 1);
            show(track.Name.value, "Pan " .. panText(track.Pan.value));
        end

    elseif cc == send1CC or cc == send2CC then
        local label = cc == send1CC and "Send 1" or "Send 2";
        local track = currentTrackOrWarn(label);
        if track ~= nil then
            local send = cc == send1CC and track.Send1 or track.Send2;
            send.value = clamp(send.value + steps * faderStep, 0, 1);
            show(track.Name.value, label .. " " .. percentText(send.value));
        end

    elseif cc == swingCC then
        local quantiser = mpc.sequencer.quantiser;
        local swing = clamp(quantiser.GetSwing() + steps * swingStep, 0, 1);
        quantiser.SetSwing(swing);
        show("Swing", string.format("%d%%", math.floor(50 + swing * 25 + 0.5)));

    elseif cc == barCC then
        mpc.sequencer.JumpByBar(steps);
        show("Playhead", (steps > 0 and "+" or "") .. steps .. (math.abs(steps) == 1 and " bar" or " bars"));
    end
end

-- Start m32helper. Returns a short message for the screen.
local function startHelper()
    if not useHelper then
        return "helper off";
    end
    if scriptFolder == nil then
        return "helper failed: script folder unknown";
    end
    local reasons = {};
    for _, name in ipairs(helperLaunchers) do
        local ok, loaded, err = pcall(package.loadlib, scriptFolder .. "/" .. name, "*");
        if ok and loaded then
            return "helper started";
        end
        reasons[#reasons + 1] = name .. ": " .. tostring(ok and err or loaded);
    end
    local message = "helper failed: " .. table.concat(reasons, "; ");
    print("kompleteKontrolM32: " .. message);
    return message;
end

-- Every knob goes through the script, which turns each message into a twist, so a Q-Link never
-- jumps to where the M32's knob happens to be, whichever mode the knobs are in.
local function addQLinkMappings()
    for _, page in ipairs(qlinkPages) do
        for i, cc in ipairs(page.ccs) do
            qlinkForCC[cc] = page.qlinks[i];
            kompleteKontrolM32.mappings.script.AddCCToScript(knobChannel, cc);
        end
    end
end

local function removeQLinkMappings()
    for _, page in ipairs(qlinkPages) do
        for _, cc in ipairs(page.ccs) do
            kompleteKontrolM32.mappings.script.RemoveCCToScript(knobChannel, cc);
        end
    end
end

--------------------------- REQUIRED FUNCTIONS -------------------------
---------------------------- Called from MPC ---------------------------

function kompleteKontrolM32.HandleMIDINoteOn(channel, note, velocity)
end

function kompleteKontrolM32.HandleMIDINoteOff(channel, note, velocity)
end

function kompleteKontrolM32.HandleMIDICC(channel, cc, value)
    local steps = stepsFrom(cc, value);
    if steps == 0 then
        return;
    end

    local qlinkIndex = qlinkForCC[cc];
    if qlinkIndex ~= nil then
        mpc.controlSurface.qlinks[qlinkIndex].Twist(steps, false);
    elseif cc >= mixerFirstCC and cc < mixerFirstCC + mixerTracks then
        handleMixer(cc - mixerFirstCC, steps);
    elseif cc >= trackCC and cc <= barCC then
        handlePerform(cc, steps);
    end
end

function kompleteKontrolM32.HandleMIDISysex(sysexChars)
end

function kompleteKontrolM32.HandleTimer()
end

function kompleteKontrolM32.OnLoad()
    resetState();

    addQLinkMappings();

    for cc = scriptFirstCC, scriptLastCC do
        kompleteKontrolM32.mappings.script.AddCCToScript(knobChannel, cc);
    end

    show("Komplete Kontrol M32 connected", startHelper());
end

function kompleteKontrolM32.OnUnload()
    for cc = scriptFirstCC, scriptLastCC do
        kompleteKontrolM32.mappings.script.RemoveCCToScript(knobChannel, cc);
    end

    removeQLinkMappings();
end
