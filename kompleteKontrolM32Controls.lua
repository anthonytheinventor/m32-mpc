-----------------------------------------------------------------------------------------------
-- kompleteKontrolM32Controls.lua
--
-- The Komplete Kontrol M32's buttons and 4-D encoder. The keyboard sends these over USB HID, which
-- a script cannot read, so m32helper turns them into MIDI on a port called "M32 Controls":
--   note N   the M32's control flag N went on (note on) or off (note off)
--   CC 20    the encoder turned: 1-63 = counts one way, 65-127 = counts the other way
--   CC 21-28 the same for knobs 1-8, once the helper has taken over the knobs and screen (CC 29)
-- and sets the button lights from CCs sent back on the same port (CC = light 0-20, value 0/4/7).
-- Knob turns, knob touches, page buttons and messages go on to kompleteKontrolM32.lua, which sends
-- its text for the M32's screen back through SendToHelper.
--
-- Turn and push act as the MPC's data wheel; pushing the encoder left, right, up or down moves
-- the cursor. Most buttons act as the matching MPC button, so Shift combinations work as on the
-- MPC. Shift + Play plays from the start. Loop, Metro and Arp switch those on and off and stay
-- lit while on. Preset up and down step through the current plugin's presets. Shift + Page -
-- mutes the current track and Shift + Page + solos it. Ideas opens Clip Launch and stays lit
-- there; pressed again, it goes back to the screen you came from. Any button without a job shows
-- its number on the MPC screen.
-----------------------------------------------------------------------------------------------

----------------------------------------- CONSTANTS -------------------------------------------

local deviceName = "kompleteKontrolM32Controls";   -- must match the file name; also the listener id
local helperPortIndex = 0;                         -- Port ordering must match ordering in .ini file

local channel = 0;
local encoderCC = 20;
local firstKnobCC = 21;         -- knobs 1-8, while the helper has the knobs and screen
local lastKnobCC = 28;
local takenOverCC = 29;         -- 127 when the helper takes them over, 0 when it gives them back
local helperId = "\x7DM32";      -- starts every sysex message for the helper
local countsPerStep = 1;        -- encoder counts per data wheel step (checked: one click = one count)
local encoderDirection = 1;

-- Flag numbers, all checked on the keyboard. A button's light number is its flag number.
local pushNote = 33;
local cursorNotes = { [21] = "cursorUp", [22] = "cursorLeft", [23] = "cursorRight", [24] = "cursorDown" };

-- Buttons that act as an MPC button: held while the M32 button is held.
local buttonNotes = {
    [0]  = "shift",       -- Shift
    [1]  = "padPerform",  -- Scale
    [3]  = "undo",        -- Undo (Shift + Undo = Redo, as on the MPC)
    [4]  = "tc",          -- Quantize: Timing Correct
    [8]  = "tapTempo",    -- Tempo
    [9]  = "play",        -- Play
    [10] = "record",      -- Rec
    [11] = "stop",        -- Stop
    [16] = "browser",     -- Browser
    [17] = "programEdit", -- Plug-in
    [18] = "main",        -- Track
};

-- Buttons that switch something on and off.
local loopNote = 6;
local metroNote = 7;
local arpNote = 2;
local ideasNote = 5;            -- Ideas: Clip Launch (the clip matrix) and back
local clipLaunchMode = "Clip Matrix";

-- Page - and Page + (14, 15) switch the knob pages on the keyboard. With Shift held they also
-- mute and solo the current track. The keyboard runs their lights, except while the helper has the
-- knobs: then kompleteKontrolM32.lua switches the pages, and each light shows there is a page that way.
local muteNote = 14;
local soloNote = 15;
local shiftNote = 0;
local playNote = 9;             -- with Shift held: play from the start

local firstKnobNote = 25;       -- a finger on knobs 1-8
local lastKnobNote = 32;

-- Preset up and down: the previous and next preset of the current plugin track, as in its list.
local presetNotes = { [12] = -1, [13] = 1 };

-- Never shown: Page - and + alone (14, 15, see above) and knob touch (25-32). Octave down and up (19, 20) change the
-- keyboard itself, and the pedal (34-36) changes all the time.
local quietNotes = { [19] = true, [20] = true, [34] = true, [35] = true, [36] = true };

local firstNote = 0;
local lastNote = 39;

-- Lights. The keyboard runs the page and octave lights itself (14, 15, 19, 20).
local lightOff = 0;
local lightDim = 4;
local lightBright = 7;
local playLight = 9;
local recordLight = 10;
local statePollMs = 250;        -- how often the Arp light is checked (it has no change signal)

------------------------------------- SHARED VARIABLES ----------------------------------------

local encoderRemainder = 0;
local pushHeld = false;
local heldButtons = {};          -- note -> MPC button name, while the M32 button is down
local playing = false;
local recordState = 0;
local arpOn = false;
local modeBeforeClipLaunch = nil; -- the mode Ideas returns to
local knobsTakenOver = false;     -- the helper has the knobs and screen

----------------------------------------- FUNCTIONS -------------------------------------------

local function resetState()
    encoderRemainder = 0;
    pushHeld = false;
    heldButtons = {};
    playing = false;
    recordState = 0;
    arpOn = false;
    modeBeforeClipLaunch = nil;
    knobsTakenOver = false;
end

local function setLight(light, level)
    kompleteKontrolM32Controls.midiOut.SendMIDICC(channel, light, level, helperPortIndex);
end

-- Show what a button did, on the M32's screen when it is in use. value is a text or a function that
-- returns one. Returns false when the screen is not in use.
local function showOnM32(title, value)
    return kompleteKontrolM32 ~= nil and kompleteKontrolM32.ShowMessage ~= nil and
           kompleteKontrolM32.ShowMessage(title, value);
end

-- The same, but on the MPC when the M32's screen is not in use.
local function showMessage(title, value)
    if not showOnM32(title, value) then
        mpc.ui.ShowTUIFeedback(title, type(value) == "function" and value() or value);
    end
end

local function onOff(on)
    return on and "On" or "Off";
end

local function lightFor(on)
    return on and lightBright or lightDim;
end

-- Light of a button that acts as an MPC button: bright while held, and Play and Rec also while
-- the MPC is playing or recording.
local function updateButtonLight(note)
    local on = heldButtons[note] ~= nil;
    if note == playLight then
        on = on or playing;
    elseif note == recordLight then
        on = on or recordState ~= 0;
    end
    setLight(note, lightFor(on));
end

local function updatePlaying(value)
    playing = value;
    updateButtonLight(playLight);
end

local function updateRecordState(value)
    -- RecordState: 0 = off, 1 = primed, 2 = recording.
    recordState = value;
    updateButtonLight(recordLight);
end

local function updateLoopLight(on)
    setLight(loopNote, lightFor(on));
end

local function updateMetroLight(on)
    setLight(metroNote, lightFor(on));
end

local function updateArpLight()
    arpOn = mpc.sequencer.arpeggiator.GetEnabled();
    setLight(arpNote, lightFor(arpOn));
end

-- Ideas opens Clip Launch, and a second press goes back to the screen it came from.
local function toggleClipLaunch()
    local mode = mpc.engineMode.CurrentMode.value;
    if mode == clipLaunchMode then
        mpc.engineMode.RequestModeChange(modeBeforeClipLaunch or "Main Mode");
    else
        modeBeforeClipLaunch = mode;
        mpc.engineMode.RequestModeChange(clipLaunchMode);
    end
end

-- The current track as a normal track, or nil when a master track is selected.
local function currentNormalTrack()
    local index = mpc.tracks.currentTrack.Index.value;
    if index < mpc.tracks.normalTracks.Count.value then
        return mpc.tracks.normalTracks[index];
    end
    return nil;
end

-- Switch the current track's Mute or Solo ("Mute" or "Solo") on or off.
local function toggleTrack(what)
    local track = currentNormalTrack();
    if track == nil then
        showMessage(what, "select a normal track");
        return;
    end
    local property = track[what];
    local on = not property.value;
    property.value = on;
    showMessage(track.Name.value, what .. (on and " on" or " off"));
end

local function updateIdeasLight(mode)
    setLight(ideasNote, lightFor(mode == clipLaunchMode));
end

local function updatePageLights(page, pages)
    setLight(muteNote, page > 1 and lightDim or lightOff);
    setLight(soloNote, page < pages and lightDim or lightOff);
end

local function handleTakenOver(on)
    knobsTakenOver = on;
    if kompleteKontrolM32 ~= nil and kompleteKontrolM32.SetTakenOver ~= nil then
        local page, pages = kompleteKontrolM32.SetTakenOver(on);
        if on then
            updatePageLights(page, pages);
        end
    end
end

-- The helper sends turns as 1-63 for that many counts one way and 65-127 for the other way.
local function countsFrom(value)
    return value >= 64 and value - 128 or value;
end

local function handleEncoder(counts)
    encoderRemainder = encoderRemainder + counts * encoderDirection;

    local steps = encoderRemainder // countsPerStep;
    if encoderRemainder < 0 then
        steps = -((-encoderRemainder) // countsPerStep);
    end
    if steps ~= 0 then
        encoderRemainder = encoderRemainder - steps * countsPerStep;
        mpc.controlSurface.dataDial.Twist(steps);
    end
end

local function releasePush()
    if pushHeld then
        pushHeld = false;
        mpc.controlSurface.dataDial.Release();
    end
end

local function stepPreset(direction)
    local current = mpc.tracks.currentTrack;
    if current.Type.value ~= "Plugin" then
        showMessage("Preset", "not a plugin track");
        return;
    end
    if direction > 0 then
        current.NextPluginPreset();
    else
        current.PrevPluginPreset();
    end
    showMessage(current.Name.value, function() return current.PluginPresetName.value; end);
end

local function releaseButton(note)
    local button = heldButtons[note];
    if button ~= nil then
        heldButtons[note] = nil;
        mpc.controlSurface[button].Release();
        updateButtonLight(note);
    end
end

--------------------- Called from kompleteKontrolM32 -------------------

-- Send the helper a command (see m32helper.c). Without a helper the message goes nowhere.
function kompleteKontrolM32Controls.SendToHelper(command)
    kompleteKontrolM32Controls.midiOut.SendMIDISysex(helperId .. command, helperPortIndex);
end

--------------------------- REQUIRED FUNCTIONS -------------------------
---------------------------- Called from MPC ---------------------------

function kompleteKontrolM32Controls.HandleMIDINoteOn(channel, note, velocity)
    if note == pushNote then
        pushHeld = true;
        mpc.controlSurface.dataDial.Hold();
        return;
    end

    local cursor = cursorNotes[note];
    if cursor ~= nil then
        mpc.controlSurface[cursor].Press();
        return;
    end

    if note == playNote and heldButtons[shiftNote] ~= nil then
        mpc.sequencer.PlayStart();
        return;
    end

    local button = buttonNotes[note];
    if button ~= nil then
        heldButtons[note] = button;
        mpc.controlSurface[button].Hold();
        updateButtonLight(note);
        if button == "tapTempo" then
            showOnM32("Tempo", function() return string.format("%.1f BPM", mpc.sequencer.GetBPM()); end);
        end
        return;
    end

    local presetDirection = presetNotes[note];
    if presetDirection ~= nil then
        setLight(note, lightBright);
        stepPreset(presetDirection);
        return;
    end

    if note == muteNote or note == soloNote then
        if heldButtons[shiftNote] ~= nil then
            toggleTrack(note == muteNote and "Mute" or "Solo");
        elseif knobsTakenOver then
            updatePageLights(kompleteKontrolM32.PageStepped(note == muteNote and -1 or 1));
        end
        return;
    end

    if note >= firstKnobNote and note <= lastKnobNote then
        if knobsTakenOver then
            kompleteKontrolM32.KnobTouched(note - firstKnobNote, true);
        end
        return;
    end

    if note == loopNote then
        local on = not mpc.sequencer.Loop.value;
        mpc.sequencer.Loop.value = on;
        showOnM32("Loop", onOff(on));
    elseif note == metroNote then
        local on = not mpc.sequencer.MetronomeEnabled.value;
        mpc.sequencer.MetronomeEnabled.value = on;
        showOnM32("Metronome", onOff(on));
    elseif note == ideasNote then
        toggleClipLaunch();
    elseif note == arpNote then
        local on = not mpc.sequencer.arpeggiator.GetEnabled();
        mpc.sequencer.arpeggiator.SetEnabled(on);
        updateArpLight();
        showOnM32("Arpeggiator", onOff(on));
    elseif not quietNotes[note] then
        mpc.ui.ShowTUIFeedback("M32 button " .. note);
    end
end

function kompleteKontrolM32Controls.HandleMIDINoteOff(channel, note, velocity)
    if note == pushNote then
        releasePush();
    elseif presetNotes[note] ~= nil then
        setLight(note, lightDim);
    elseif note >= firstKnobNote and note <= lastKnobNote then
        if knobsTakenOver then
            kompleteKontrolM32.KnobTouched(note - firstKnobNote, false);
        end
    else
        releaseButton(note);
    end
end

function kompleteKontrolM32Controls.HandleMIDICC(channel, cc, value)
    if cc == encoderCC then
        handleEncoder(countsFrom(value));
    elseif cc == takenOverCC then
        handleTakenOver(value > 0);
    elseif knobsTakenOver and cc >= firstKnobCC and cc <= lastKnobCC then
        kompleteKontrolM32.KnobTurned(cc - firstKnobCC, countsFrom(value));
    end
end

function kompleteKontrolM32Controls.HandleMIDISysex(sysexChars)
end

function kompleteKontrolM32Controls.HandleTimer()
    if mpc.sequencer.arpeggiator.GetEnabled() ~= arpOn then
        updateArpLight();
    end
end

function kompleteKontrolM32Controls.OnLoad()
    resetState();

    for cc = encoderCC, takenOverCC do
        kompleteKontrolM32Controls.mappings.script.AddCCToScript(channel, cc);
    end
    for note = firstNote, lastNote do
        kompleteKontrolM32Controls.mappings.script.AddNoteToScript(channel, note);
    end

    mpc.sequencer.Playing:listen(updatePlaying, deviceName);
    mpc.sequencer.RecordState:listen(updateRecordState, deviceName);
    mpc.sequencer.Loop:listen(updateLoopLight, deviceName);
    mpc.sequencer.MetronomeEnabled:listen(updateMetroLight, deviceName);
    mpc.engineMode.CurrentMode:listen(updateIdeasLight, deviceName);

    for note, _ in pairs(buttonNotes) do
        updateButtonLight(note);
    end
    for note, _ in pairs(presetNotes) do
        setLight(note, lightDim);
    end
    updatePlaying(mpc.sequencer.Playing.value);
    updateRecordState(mpc.sequencer.RecordState.value);
    updateLoopLight(mpc.sequencer.Loop.value);
    updateMetroLight(mpc.sequencer.MetronomeEnabled.value);
    updateArpLight();
    updateIdeasLight(mpc.engineMode.CurrentMode.value);

    kompleteKontrolM32Controls.timer.Start(statePollMs);

    mpc.ui.ShowTUIFeedback("M32 buttons and encoder connected");

    if kompleteKontrolM32 ~= nil and kompleteKontrolM32.HelperConnected ~= nil then
        kompleteKontrolM32.HelperConnected();
    end
end

function kompleteKontrolM32Controls.OnUnload()
    kompleteKontrolM32Controls.timer.Stop();

    mpc.sequencer.Playing:stopListening(deviceName);
    mpc.sequencer.RecordState:stopListening(deviceName);
    mpc.sequencer.Loop:stopListening(deviceName);
    mpc.sequencer.MetronomeEnabled:stopListening(deviceName);
    mpc.engineMode.CurrentMode:stopListening(deviceName);

    releasePush();
    for note, _ in pairs(heldButtons) do
        releaseButton(note);
    end

    for note, _ in pairs(buttonNotes) do
        setLight(note, lightOff);
    end
    for note, _ in pairs(presetNotes) do
        setLight(note, lightOff);
    end
    setLight(loopNote, lightOff);
    setLight(metroNote, lightOff);
    setLight(arpNote, lightOff);
    setLight(ideasNote, lightOff);

    for note = firstNote, lastNote do
        kompleteKontrolM32Controls.mappings.script.RemoveNoteToScript(channel, note);
    end
    for cc = encoderCC, takenOverCC do
        kompleteKontrolM32Controls.mappings.script.RemoveCCToScript(channel, cc);
    end
end
