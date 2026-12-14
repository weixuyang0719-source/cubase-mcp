static const MappedParameter mappedParameterTable[]={
    {4,"","inputGain",0},
    {5,"","inputPhase",0},
    {6,"InputFilter","bypass",0},
    {7,"InputFilter","lowCutOn",0},
    {8,"InputFilter","lowCutFreq",0},
    {9,"InputFilter","lowCutSlope",0},
    {10,"InputFilter","highCutOn",0},
    {11,"InputFilter","highCutFreq",0},
    {12,"InputFilter","highCutSlope",0},
    {10000,"Panner","panX",0},
    {10001,"Panner","panY",0},
    {10002,"Panner","panZ",0},
    {10003,"Panner","panX2",0},
    {10100,"Panner","stereoPanType",0},
    {21000,"Sends","on",8},
    {22000,"Sends","volume",8},
    {23000,"Sends","prePost",8},
    {24000,"Sends","panner:panX",8},
    {25000,"Sends","panner:panY",8},
    {26000,"Sends","panner:panZ",8},
    {30000,"","recordEnable",0},
    {30001,"","monitor",0},
    {40000,"","readEnable",0},
    {40001,"","writeEnable",0},
    {50000,"","mute",0},
    {50001,"","solo",0},
    {50002,"","soloDefeat",0},
    {50004,"","listen",0},
    {60000,"","selected",0},
    {70001,"DirectRouting","summingMode",0},
    {70002,"","outputBusEnable",0},
    {70003,"DirectRouting","on",8},
    {81000,"Foldbacks","on",4},
    {82000,"Foldbacks","volume",4},
    {83000,"Foldbacks","prePost",4},
    {84000,"Foldbacks","panner:panX",4},
    // ---------------------------------------------------------------------------
    // Expansion block. These rows are HYPOTHESES about which scope each identifier
    // belongs to, taken from parameter-vocabulary.json (392 extracted identifiers,
    // of which the block above probed 31). A name is looked up through the scope
    // recorded here, so a row that reports missing means "not under this scope",
    // not "does not exist" -- the same name may resolve under another scope.
    //
    // `python parameter_gap_report.py` lists what is still unattempted.
    // ---------------------------------------------------------------------------
    // Tempo and time base. The most valuable group here: a readable tempo settles
    // whether native event coordinates are seconds or beats, which a wall-clock
    // transport measurement alone cannot decide (at exactly 60 BPM they agree).
    {90004,"","click",0},
    {90005,"","clickVolume",0},
    {90006,"","clickPan",0},
    // Tempo is NOT reachable here. 90000-90003 (tempo, rehearsalTempo, timeFormat,
    // timeFormat2) were probed and reported missing, and static evidence now explains
    // why: they are attributes of the tempo-TRACK object (MTempoTrackAccessor), whose
    // seconds-per-beat lives as a float32 at +0x48, not parameters of a channel. No
    // scope under this tree will ever resolve them, so re-probing would only add four
    // permanently-missing rows to every scan. See time-unit-resolved.md.
    // Panning. The handoff records that `pan` was not found under that name; the
    // vocabulary contains a bare `pan` plus the surround set, so try both the
    // channel scope and the Panner scope rather than assuming either.
    {91000,"","pan",0},
    {91001,"Panner","pan",0},
    {91002,"Panner","panLaw",0},
    {91003,"Panner","linkedPanner",0},
    {91004,"Panner","panCenterLevel",0},
    {91005,"Panner","panDivXFront",0},
    {91006,"Panner","panDivXRear",0},
    {91007,"Panner","panDivFrontRear",0},
    {91008,"Panner","panEnableSpeaker",0},
    {91009,"Panner","lfeGain",0},
    // Automation switches and modes.
    {92000,"","suspendAutomation",0},
    {92001,"","touch",0},
    {92002,"","latch",0},
    {92003,"","trim",0},
    {92004,"","track:automationMode",0},
    // Control Room. Most of these are probably not channel parameters at all; the
    // rows exist to establish that, since a clean "missing" is information and a
    // silent omission is not.
    {93000,"","disableControlRoom",0},
    {93001,"","controlRoomArrangement",0},
    {93002,"","multipleMonitorSource",0},
    {93003,"","outputSpeakerName",0},
    {93004,"","speakerName",0},
    {93005,"","speakersolo:rear-to-front",0},
    // Edit and view state.
    {94000,"","snapOnOff",0},
    {94001,"","gridType",0},
    {94002,"","hZoomMode",0},
    {94003,"","vZoomMode",0},
    {94004,"","eventFadeIn",0},
    {94005,"","eventFadeOut",0},
    {94006,"","eventGain",0},
    {94007,"","eventTrimStart",0},
    {94008,"","eventTrimEnd",0},
    {94009,"","eventSlip",0},
    // ---------------------------------------------------------------------------
    // Domain 23 `surround` — the SPATIAL half of the Panner node, plus the surround
    // METERING identifiers. APPENDED, never reordered: the block above is another
    // agent's and its mapping ids are cited in `domain-designs-6.md`, so a renumbering
    // would silently invalidate that document.
    //
    // WHY THIS IS THE RIGHT FIRST STEP FOR THE DOMAIN, in the survey's own words: the
    // panner is a real child node on every channel, `mapped_parameters.inc` already walks
    // category children by identifier and looks up keys on them, and `panZ` ALREADY
    // RESOLVES live — so this is a table change, not a code change, and it is read-only.
    //
    // WHAT IT IS EXPECTED TO FIND, recorded BEFORE the measurement so the result cannot be
    // read backwards: 91003-91009 already returned `parameter_available:false` on all three
    // channels of this (stereo) project, and `panY`/`panZ` resolve with an EMPTY display
    // string — i.e. the keys resolve because the stereo panner exposes the slot, not because
    // this project is multi-channel. The prior is therefore that most of the block below
    // reports false in THIS project, and a false is a real finding about the project rather
    // than about the host. Each row's own comment says which of the two it can distinguish.
    //
    // 95000..95009 — VST MultiPanner / 3D panner keys the stereo panner does not expose.
    {95000,"Panner","pannerType",0},
    {95001,"Panner","panVolume",0},
    {95002,"Panner","panY2",0},
    {95003,"Panner","mirrorMode",0},
    {95004,"Panner","mixconvertor",0},
    {95005,"Panner","outArrSelect1",0},
    {95006,"Panner","panDivXFront",0},
    {95007,"Panner","panDivXRear",0},
    {95008,"Panner","panDivFrontRear",0},
    {95009,"Panner","panEnableSpeaker",0},
    // 95010..95015 — surround METERING. These are the identifiers that make the parameter
    // model's multi-channel awareness visible: `meterLfe`/`meterLs`/`meterRs`/`meterC` exist
    // in the host's vocabulary and a stereo channel has no surround speaker to meter, so a
    // false here is EXPECTED and a TRUE would mean this project already carries a
    // multi-channel path. Both readings are informative; neither is a code change.
    //
    // `meterLfe`/`meterLs`/`meterRs` are probed with NO category, because metering is a
    // channel-level path rather than a Panner child — a row that reported missing under
    // `Panner` would say nothing about whether the key exists elsewhere, and the table's own
    // header already records that "a row that reports missing means 'not under this scope'".
    {95010,"","meterC",0},
    {95011,"","meterLs",0},
    {95012,"","meterRs",0},
    {95013,"","meterLfe",0},
    {95014,"","meterMaxLs",0},
    {95015,"","meterMaxLfe",0},
};
