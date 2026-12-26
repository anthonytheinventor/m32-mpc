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
-- change here (see knobModeFrom below). In Absolute mode a full turn covers a target's full range
-- (see catchUp below).
--
-- The M32's buttons and 4-D encoder use USB HID, which a script cannot read. On load this script
-- starts m32helper (in the same folder as this script), a separate program that turns them into MIDI on a port called
-- "M32 Controls"; kompleteKontrolM32Controls.lua handles that port.
--
-- The helper can also take over the M32's knobs and screen, and this script asks it to. The knobs
-- then have no end stops, whatever their setting, and arrive through KnobTurned instead of as CCs.
-- The screen shows the name and value of the knob in use, what a button just did, or otherwise the
-- current track and the tempo. This script keeps track of the knob page.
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

-- First CC of each knob page. Each page has 8 knobs.
local pageFirstCCs = { 14, 22, 102, 110 };

-- What the M32's screen shows for a moment when you switch to each page.
local pageScreens = {
    { "Page 1: Q-Link banks", "1 and 2" },
    { "Page 2: Q-Link banks", "3 and 4" },
    { "Page 3: track volumes", "Mixer" },
    { "Page 4: current track", "Perform" },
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

local faderStep = 1 / 127;                 -- volume, pan and send change per Relative step
local swingStep = 0.04;                    -- the same for swing: 1% on the MPC's scale (50-75%)

-- What an Absolute knob covers on Q-Link targets whose own range is too wide for 128 positions,
-- and that whole range, which a knob without end stops covers. All move in whole units.
local qlinkRanges = {
    ["SEQUENCE TEMPO"] = { 60, 187, 20, 999 },
    ["GLOBAL TEMPO"] = { 60, 187, 20, 999 },
    ["SEQUENCE LENGTH"] = { 1, 128, 1, 12600 },
};

-- Knobs taken over by the helper. About 110 clicks make a full turn.
local useScreen = true;                    -- false leaves the knobs and screen to the keyboard
local endless = "endless";                 -- stands for the previous position of such a knob
local clicksPerItem = 6;                   -- clicks to the next track, preset or bar
local knobHoldMs = 3000;                   -- the last knob stays on the screen this long
local messageHoldMs = 2000;                -- the same for a page name or a button's message
local screenColumns = 21;                  -- characters in a line of small text

-- The screen saver starts after this many minutes without use; 0 turns it off.
local screenSaverMinutes = 3;

local timerMs = 40;                        -- while a value or the screen has to keep up
local idleTimerMs = 250;                   -- while the screen shows the track and tempo

local settleMs = 300;                      -- the MPC has applied a knob's last value after this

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
local followed = {};                       -- cc -> the value a knob has reached (see catchUp)
local settleFrom = nil;                    -- when a knob last moved a value, until it has settled
local timerInterval = nil;                 -- of the running timer, or nil

local loaded = false;
local takenOver = false;                   -- the helper has the knobs and screen
local currentPage = 1;                     -- knob page, 1-4, while taken over
local touched = {};                        -- knob (0-7) -> true while a finger is on it
local clicksLeft = {};                     -- cc -> clicks not yet turned into a track, preset or bar
local barsMoved = 0;                       -- bars the Bar knob has moved since it was touched
local shown = nil;                         -- what is on the screen for now: read, holdMs, from, cc; nil = idle
local screenText = nil;                    -- what the screen shows

----------------------------------------- FUNCTIONS -------------------------------------------

local function resetState()
    lastValue = {};
    qlinkForCC = {};
    followed = {};
    mixerBase = 0;
    settleFrom = nil;
    timerInterval = nil;
    takenOver = false;
    currentPage = 1;
    touched = {};
    clicksLeft = {};
    barsMoved = 0;
    shown = nil;
    screenText = nil;
end

-- Milliseconds since a reading of the timer's clock, which wraps at 32 bits.
local function msSince(time)
    return (kompleteKontrolM32.timer.Now() - time) & 0xFFFFFFFF;
end

-- Starting a running timer would delay its next tick, so a fast turn would hold it back.
local function runTimer(interval)
    if timerInterval ~= interval then
        timerInterval = interval;
        if interval ~= nil then
            kompleteKontrolM32.timer.Start(interval);
        else
            kompleteKontrolM32.timer.Stop();
        end
    end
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

-- Turn a knob message into a signed number of steps. For an Absolute knob, also returns the
-- position it came from.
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
    return steps, previous;
end

local function clamp(value, low, high)
    if value < low then
        return low;
    elseif value > high then
        return high;
    end
    return value;
end

-- The value a knob has reached, or the MPC's own when something else moved it since.
--
-- The MPC applies a value a moment after it is set and rounds many of them, so the script keeps
-- its own copy. HandleTimer reads what the MPC made of it once the knob rests; if that has
-- changed by the next turn, something else moved the value and the knob starts from there. It also
-- starts from the MPC's value after a change of track, since most knobs then have a new target.
local function reachedValue(cc, get)
    local last = followed[cc];
    if last ~= nil and last.track == mpc.tracks.currentTrack.Index.value and
       (last.settled == nil or last.settled == get()) then
        return last.value;
    end
    return get();
end

local function setReached(cc, value, get, set)
    local track = mpc.tracks.currentTrack.Index.value;
    local last = followed[cc];
    if last ~= nil and last.track ~= track and last.resend ~= nil then
        pcall(last.resend);                             -- finish the last track's value first
    end
    followed[cc] = { value = value, get = get, track = track };
    set(value);
    settleFrom = kompleteKontrolM32.timer.Now();
    runTimer(timerMs);
end

-- Move a value with an Absolute knob, without a jump. The value covers its remaining range while
-- the knob covers the rest of its own, so both reach either end together, and from then on the
-- value matches the knob. get and set read and write the value; low and high are its ends.
local function catchUp(cc, steps, previous, low, high, get, set)
    local value = reachedValue(cc, get);
    low = math.min(low, value);
    high = math.max(high, value);
    if steps > 0 then
        value = value + (high - value) * steps / (127 - previous);
    else
        value = value + (value - low) * steps / previous;
    end
    setReached(cc, value, get, set);
end

-- Move a value with a knob that has no end stops: one stepSize per click.
local function moveEndless(cc, steps, stepSize, low, high, get, set)
    setReached(cc, clamp(reachedValue(cc, get) + steps * stepSize, low, high), get, set);
end

-- Move a value between 0 and 1. previous is nil for a Relative knob, which adds its steps.
local function moveValue(cc, steps, previous, relativeStep, get, set)
    if previous == nil then
        set(clamp(get() + steps * relativeStep, 0, 1));
        return;
    elseif previous == endless then
        moveEndless(cc, steps, faderStep, 0, 1, get, set);
    else
        catchUp(cc, steps, previous, 0, 1, get, set);
    end
    -- The MPC can drop the last of many quick changes, so HandleTimer sends it once more.
    followed[cc].resend = function() set(followed[cc].value); end;
end

local function moveProperty(cc, steps, previous, property)
    moveValue(cc, steps, previous, faderStep,
        function() return property.value; end,
        function(value) property.value = value; end);
end

local function wholeNumber(value)
    return math.floor(value + 0.5);
end

-- A Q-Link's position from 0 to 127. The MPC rounds it down, so take the middle of the step:
-- the first click then never moves the value the wrong way.
local function qlinkPosition(qlink)
    local position = qlink.GetPosition();
    if position > 0 and position < 127 then
        position = position + 0.5;
    end
    return position;
end

local function handleQLink(cc, qlink, steps, previous)
    if previous == nil then
        qlink.Twist(steps, false);
        return;
    end

    local low, high = 0, 127;
    local get = function() return qlinkPosition(qlink); end;
    local set = function(value) qlink.SetPosition(wholeNumber(value)); end;

    local range = qlinkRanges[string.upper(qlink.TargetName.value)];
    if range ~= nil then
        low, high = range[1], range[2];
        if previous == endless then
            low, high = range[3], range[4];
        end
        get = function() return qlink.GetValue(); end;
        set = function(value) qlink.SetValue(wholeNumber(value)); end;
    end

    if previous == endless then
        moveEndless(cc, steps, 1, low, high, get, set);
    else
        catchUp(cc, steps, previous, low, high, get, set);
    end
end

-- Show a message on the MPC. While the M32's own screen is in use, it shows the knobs instead.
local function show(primary, secondary)
    if takenOver then
        return;
    end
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

-- The track a Mixer knob controls, or nil when there is none, and its index.
local function mixerTrack(cc)
    local current = currentNormalTrack();
    if current ~= nil then
        mixerBase = (current // mixerTracks) * mixerTracks;
    end

    local index = mixerBase + cc - mixerFirstCC;
    if index >= mpc.tracks.normalTracks.Count.value then
        return nil, index;
    end
    return mpc.tracks.normalTracks[index], index;
end

local function handleMixer(cc, steps, previous)
    local track, index = mixerTrack(cc);
    if track == nil then
        show("Mixer", "no track " .. (index + 1));
        return;
    end
    moveProperty(cc, steps, previous, track.Volume);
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

local function handlePerform(cc, steps, previous)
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
        -- Stay with this track: the value is sent once more a moment later (see moveValue), when
        -- another track may be the current one.
        local index = current.Index.value;
        local normal = currentNormalTrack() ~= nil;
        local volume = normal and mpc.tracks.normalTracks[index].Volume or current.Volume;
        moveValue(cc, steps, previous, faderStep,
            function() return volume.value; end,
            function(value)
                if normal or current.Index.value == index then
                    volume.value = value;
                end
            end);
        show(current.Name.value, "Volume " .. dbText(current.VolumeDB.value));

    elseif cc == panCC then
        local track = currentTrackOrWarn("Pan");
        if track ~= nil then
            -- Center falls between two positions of an Absolute knob, so both of them mean center.
            local pan = track.Pan;
            moveValue(cc, steps, previous, faderStep,
                function() return pan.value; end,
                function(value) pan.value = math.abs(value - 0.5) < 0.004 and 0.5 or value; end);
            show(track.Name.value, "Pan " .. panText(track.Pan.value));
        end

    elseif cc == send1CC or cc == send2CC then
        local label = cc == send1CC and "Send 1" or "Send 2";
        local track = currentTrackOrWarn(label);
        if track ~= nil then
            local send = cc == send1CC and track.Send1 or track.Send2;
            moveProperty(cc, steps, previous, send);
            show(track.Name.value, label .. " " .. percentText(send.value));
        end

    elseif cc == swingCC then
        local quantiser = mpc.sequencer.quantiser;
        local swing = nil;
        moveValue(cc, steps, previous, swingStep,
            function() return quantiser.GetSwing(); end,
            function(value) swing = value; quantiser.SetSwing(value); end);
        show("Swing", string.format("%d%%", wholeNumber(50 + swing * 25)));

    elseif cc == barCC then
        mpc.sequencer.JumpByBar(steps);
        barsMoved = barsMoved + steps;
        show("Playhead", (steps > 0 and "+" or "") .. steps .. (math.abs(steps) == 1 and " bar" or " bars"));
    end
end

local function turnKnob(cc, steps, previous)
    local qlinkIndex = qlinkForCC[cc];
    if qlinkIndex ~= nil then
        handleQLink(cc, mpc.controlSurface.qlinks[qlinkIndex], steps, previous);
    elseif cc >= mixerFirstCC and cc < mixerFirstCC + mixerTracks then
        handleMixer(cc, steps, previous);
    elseif cc >= trackCC and cc <= barCC then
        handlePerform(cc, steps, previous);
    end
end

-- A track name and what the knob does to it, short enough for one line of the screen.
local function trackTitle(track, what)
    return string.sub(track.Name.value, 1, screenColumns - #what - 1) .. " " .. what;
end

-- What a knob controls: its name, its value and its level from 0 to 1, or nil for no level.
local function describe(cc)
    local qlinkIndex = qlinkForCC[cc];
    if qlinkIndex ~= nil then
        local qlink = mpc.controlSurface.qlinks[qlinkIndex];
        if qlink.TargetName.value == "" then
            return "Q-Link " .. (qlinkIndex + 1), "not set", nil;
        end
        return qlink.TargetName.value, qlink.ValueString.value, qlink.GetPosition() / 127;
    end

    if cc < mixerFirstCC + mixerTracks then
        local track, index = mixerTrack(cc);
        if track == nil then
            return "Track " .. (index + 1), "no track", nil;
        end
        return trackTitle(track, "Volume"), dbText(track.VolumeDB.value), track.Volume.value;
    end

    local current = mpc.tracks.currentTrack;
    if cc == trackCC then
        return "Track", current.Name.value, nil;
    elseif cc == presetCC then
        if current.Type.value ~= "Plugin" then
            return "Preset", "not a plugin track", nil;
        end
        return trackTitle(current, "Preset"), current.PluginPresetName.value, nil;
    elseif cc == volumeCC then
        return trackTitle(current, "Volume"), dbText(current.VolumeDB.value), current.Volume.value;
    elseif cc == swingCC then
        local swing = mpc.sequencer.quantiser.GetSwing();
        return "Swing", string.format("%d%%", wholeNumber(50 + swing * 25)), swing;
    elseif cc == barCC then
        if barsMoved == 0 then
            return "Playhead", "by bar", nil;
        end
        return "Playhead", string.format("%+d %s", barsMoved, math.abs(barsMoved) == 1 and "bar" or "bars"), nil;
    end

    local label = cc == panCC and "Pan" or cc == send1CC and "Send 1" or "Send 2";
    local index = currentNormalTrack();
    if index == nil then
        return label, "select a normal track", nil;
    end
    local track = mpc.tracks.normalTracks[index];
    if cc == panCC then
        return trackTitle(track, label), panText(track.Pan.value), track.Pan.value;
    end
    local send = cc == send1CC and track.Send1 or track.Send2;
    return trackTitle(track, label), percentText(send.value), send.value;
end

-- The screen draws plain ASCII only.
local function plainText(text)
    text = text:gsub("\u{221E}", "inf"):gsub("[\xC2-\xF4][\x80-\xBF]*", "?");
    return (text:gsub("[^ -~]", " "));
end

-- Put a title, a value and a level (0 to 1, or nil) on the M32's screen.
local function drawScreen(title, value, level)
    local bar = level ~= nil and 1 + wholeNumber(clamp(level, 0, 1) * 100) or 127;
    local text = string.char(bar) .. plainText(title):sub(1, screenColumns) .. "\n" ..
                 plainText(value):sub(1, 2 * screenColumns);
    if text ~= screenText then
        screenText = text;
        kompleteKontrolM32Controls.SendToHelper("\3" .. text);
    end
end

-- The current track, with the tempo and the knob page above it.
local function drawIdle()
    if mpc.tracks.normalTracks.Count.value == 0 then
        drawScreen("", "", nil);                   -- no project yet
        return;
    end
    local tempo = string.format("%.1f BPM", mpc.sequencer.GetBPM());
    local page = "Page " .. currentPage;
    drawScreen(tempo .. string.rep(" ", screenColumns - #tempo - #page) .. page,
               mpc.tracks.currentTrack.Name.value, nil);
end

-- Show something for a while. read returns its title, value and level. The MPC applies a change a
-- moment after it is made, so HandleTimer reads again for as long as this is on the screen.
local function showFor(holdMs, read, cc)
    shown = { read = read, holdMs = holdMs, cc = cc, from = kompleteKontrolM32.timer.Now() };
    drawScreen(read());
    runTimer(timerMs);
end

local function showPage()
    local page = pageScreens[currentPage];
    showFor(messageHoldMs, function() return page[1], page[2], nil; end);
end

local function isShown(cc)
    return shown ~= nil and shown.cc == cc;
end

local function showKnob(cc)
    if not takenOver then
        return;
    end
    if not isShown(cc) then
        barsMoved = 0;
    end
    showFor(knobHoldMs, function() return describe(cc); end, cc);
end

-- Ask the helper to take over the knobs and screen, or to give them back.
local function askForKnobs(on)
    if useScreen and kompleteKontrolM32Controls ~= nil and kompleteKontrolM32Controls.SendToHelper ~= nil then
        kompleteKontrolM32Controls.SendToHelper(on and "\1" or "\2");
        if on then
            local minutes = screenSaverMinutes > 0 and math.min(math.ceil(screenSaverMinutes), 126) or 127;
            kompleteKontrolM32Controls.SendToHelper("\4" .. string.char(minutes));
        end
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

-- Every knob goes through the script, so a Q-Link never jumps to where the M32's knob happens to
-- be, whichever mode the knobs are in.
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

------------------ Called from kompleteKontrolM32Controls ---------------

-- That script has loaded, so the helper can now be asked.
function kompleteKontrolM32.HelperConnected()
    if loaded then
        askForKnobs(true);
    end
end

-- The helper has taken over the knobs and screen, or given them back. Returns the knob page.
function kompleteKontrolM32.SetTakenOver(on)
    takenOver = on;
    touched = {};
    screenText = nil;
    if on then
        showPage();
    else
        shown = nil;
    end
    return currentPage, #pageFirstCCs;
end

-- A knob (0-7) turned by a number of clicks.
function kompleteKontrolM32.KnobTurned(knob, clicks)
    local cc = pageFirstCCs[currentPage] + knob;
    if not isShown(cc) then
        showKnob(cc);                              -- first, since it starts the count of bars
    end
    if cc == trackCC or cc == presetCC or cc == barCC then
        local left = clicksLeft[cc] or 0;
        if left * clicks < 0 then
            left = 0;                              -- turned the other way
        end
        left = left + clicks;
        local items = left > 0 and left // clicksPerItem or -(-left // clicksPerItem);
        clicksLeft[cc] = left - items * clicksPerItem;
        clicks = items;
    end
    if clicks ~= 0 then
        turnKnob(cc, clicks, endless);
    end
    showKnob(cc);
end

-- A finger landed on a knob (0-7) or left it.
function kompleteKontrolM32.KnobTouched(knob, on)
    if not takenOver then
        return;
    end
    touched[knob] = on or nil;
    if on then
        barsMoved = 0;
        clicksLeft = {};
        showKnob(pageFirstCCs[currentPage] + knob);
    elseif shown ~= nil and shown.cc ~= nil then
        shown.from = kompleteKontrolM32.timer.Now();
    end
end

-- Show what a button did on the M32's screen. value is a text, or a function that returns one that
-- may still change. Returns false when the screen is not in use.
function kompleteKontrolM32.ShowMessage(title, value)
    if takenOver then
        local read = type(value) == "function" and value or function() return value; end;
        showFor(messageHoldMs, function() return title, read(), nil; end);
    end
    return takenOver;
end

-- A page button went down: -1 = the page before, 1 = the page after. Returns the knob page.
function kompleteKontrolM32.PageStepped(direction)
    if takenOver then
        currentPage = clamp(currentPage + direction, 1, #pageFirstCCs);
        showPage();
    end
    return currentPage, #pageFirstCCs;
end

--------------------------- REQUIRED FUNCTIONS -------------------------
---------------------------- Called from MPC ---------------------------

function kompleteKontrolM32.HandleMIDINoteOn(channel, note, velocity)
end

function kompleteKontrolM32.HandleMIDINoteOff(channel, note, velocity)
end

function kompleteKontrolM32.HandleMIDICC(channel, cc, value)
    local steps, previous = stepsFrom(cc, value);
    if steps == 0 then
        return;
    end

    turnKnob(cc, steps, previous);
end

function kompleteKontrolM32.HandleMIDISysex(sysexChars)
end

-- Finish the values that knobs have moved, once no knob has moved one for a while.
local function settleValues()
    if settleFrom == nil or msSince(settleFrom) < settleMs then
        return;
    end
    settleFrom = nil;
    for _, last in pairs(followed) do
        if last.resend ~= nil then
            pcall(last.resend);                         -- fails if its track is gone
            last.resend = nil;
            settleFrom = kompleteKontrolM32.timer.Now();
        elseif last.settled == nil then
            local ok, value = pcall(last.get);
            last.settled = ok and value or false;       -- false: read the value again next time
        end
    end
end

function kompleteKontrolM32.HandleTimer()
    settleValues();
    if shown ~= nil and msSince(shown.from) >= shown.holdMs and (shown.cc == nil or next(touched) == nil) then
        shown = nil;
    end
    if shown ~= nil then
        drawScreen(shown.read());
    elseif takenOver then
        drawIdle();
    end
    runTimer((settleFrom ~= nil or shown ~= nil) and timerMs or takenOver and idleTimerMs or nil);
end

function kompleteKontrolM32.OnLoad()
    resetState();

    addQLinkMappings();

    for cc = scriptFirstCC, scriptLastCC do
        kompleteKontrolM32.mappings.script.AddCCToScript(knobChannel, cc);
    end

    show("Komplete Kontrol M32 connected", startHelper());

    loaded = true;
    askForKnobs(true);
end

function kompleteKontrolM32.OnUnload()
    loaded = false;
    askForKnobs(false);
    kompleteKontrolM32.timer.Stop();
    timerInterval = nil;

    for cc = scriptFirstCC, scriptLastCC do
        kompleteKontrolM32.mappings.script.RemoveCCToScript(knobChannel, cc);
    end

    removeQLinkMappings();
end
