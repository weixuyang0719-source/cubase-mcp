"""Small, opt-in job examples. They are data, never dispatched."""

from .synth_codec import FAMILIES, NEXUS, PP, SERUM, SPIRE, VITAL


def _op(op, **fields):
    return dict(op=op, **fields)


def guide(plugin=None):
    tracks = "@selected"
    serum = [
        _op("set", target="Filter 1", params=dict(Enable=1, Freq=0.51)),
        _op("set", target="Route 1", params=dict(RoutingDest="kRoutingDestFilter")),
        _op("set", target="ENV 1", params=dict(Release="85ms")),
        _op("set", target="ENV 2", params=dict(Attack="2ms", Decay="160ms", Sustain=0, Curve2=79)),
        _op("mod", source="ENV 2", target="WT A.pos", amount=32),
        _op("mod", source="ENV 2", target="Filter 1.cutoff", amount=44),
        _op("set", target="Macro 1", name="Space", params=dict(Value=10)),
        _op("fx", action="add", type="Delay", ref="echo", mix=23, params=dict(Feedback=23)),
        _op("fx", action="add", type="Reverb", ref="room", mix=19),
        _op("mod", source="Macro 1", target="echo.mix", amount=19, bipolar=False),
    ]
    examples = {
        SERUM: dict(
            envelope_levels=dict(
                action="plan", source="<your-preset.vstpreset>",
                fields=["modules.Env0", "modules.Env1"],
                edits=[
                    _op("set", target="ENV 1", params=dict(Sustain="-19 dB")),
                    _op("set", target="ENV 2", params=dict(Sustain={"display": "14%"})),
                ],
            ),
            envelope_units="Serum 2.0.20 plain 0..1. '14%' keeps the old plain 0.14, about -34.2 dB on ENV 1, 2% on ENV 2–4. Use options=env_levels for units. Use reload_check with display_query='Sustain' for a fresh controller reading.",
            start="For a fresh Serum 2 instance use workflow.init. Prepend the wave edit to pluck.edits to choose a table.",
            inspect=dict(
                action="inspect",
                track=tracks,
                fields=["fx", "voices", "filters", "source_routes", "modulations"],
                trace=["WT A.pos", "Filter 1.cutoff"],
                audit_files=True,
                options="WT A",
            ),
            wave=_op("wave", target="WT A", path="<wav>", params=dict(TablePos=20, RandomPhase=0)),
            wave_by_name=_op("wave", target="WT A", query="<unique WAV name>", roots=["<Tables folder>"]),
            enable_filter=[
                _op("set", target="Filter 1", params=dict(Enable=1, Freq=0.51)),
                _op("set", target="Route 1", params=dict(RoutingDest="kRoutingDestFilter")),
            ],
            pluck=dict(
                action="apply",
                track=tracks,
                edits=serum,
                display_query="Env 1 Release",
                fields=["fx", "modulations", "modules"],
            ),
            lfo=_op(
                "set",
                target="LFO 1",
                division="1/16",
                points=[[0, 0], [0.5, 1, 0.62], [1, 0]],
                params=dict(Mode="Envelope"),
            ),
            split=[
                _op(
                    "fx",
                    action="add",
                    type="Split3",
                    index=0,
                    ref="bands",
                    params=dict(Freq=260, Freq2=2100),
                ),
                _op("fx", action="move", ref="fx:0", split="bands", branch=2),
            ],
            sample=_op("source", kind="sample", path="<wav>", level="68%", on=True),
            automate=[_op("expose", target="fx:0.Feedback"), _op("expose", target="fx:1.Damp")],
            automation="For Delay then Reverb. Within a batch, echo.Feedback or the initial fx:0.Feedback stays with that instance, even after reordering. Inspect fields=['fx_automation'] for ParamIDs, readback labels and values. Passing expose=['mix','Feedback'] while adding Delay also works. Use automation_edit with the returned ID. A different bus has different IDs.",
            options=[
                "WT A",
                "WT B",
                "WT C",
                "env",
                "lfo",
                "fx",
                "expose",
                "filters",
                "voices",
                "sources",
                "targets",
            ],
            handles="Use the original ref throughout a job or the ref on add. Unique type, e.g. Delay, or Delay #2 (1-based). Index is 0-based. Reinspect after submitting.",
            gestures=[
                dict(op="fx", ref="Reverb", before="Delay"),
                dict(op="fx", ref="Delay", action="bypass"),
                dict(op="bind", source="ENV 2", targets={"WT A.pos": 23, "Filter 1.cutoff": 31}),
            ],
        ),
        PP: dict(
            inspect=dict(
                action="inspect",
                track=tracks,
                fields=["fx", "lanes", "generators", "modulations", "wavetables"],
            ),
            effects=[
                _op("fx", action="add", type="Delay", lane=1, ref="echo", mix=0.17),
                _op("fx", action="add", clone_ref="echo", ref="copy", mix=0.075),
            ],
            setup_from_empty=[
                _op("generator", action="add", type="group"),
                _op("generator", action="add", type="analog_generator"),
                _op("generator", action="add", type="env_output", params={"output.target": "lane_0"}),
                _op("modulator", action="add", type="lfo"),
                _op("mod", source="modulators.0", target="voice.modules.1.oscillator.pitch", amount=0.2),
            ],
            wave=_op("wave", index=4, path="<wav>", frame=101),
            indices="Generator index 4 is an example. Choose the actual 0-based generator index from inspect.",
        ),
        VITAL: dict(
            inspect=dict(
                action="inspect",
                track=tracks,
                fields=["active_fx", "fx_timing", "lfos", "env_times_ms", "sample", "wavetables"],
            ),
            edits=[
                _op("wave", target="WT A", path="<wav>"),
                _op("set", params=dict(env_1_release="85ms")),
                _op("macro", number=1, name="Motion"),
                _op(
                    "mod",
                    source="ENV 2",
                    targets=[
                        dict(target="WT A.Pos", amount=0.24),
                        dict(target="Filter 1.Cutoff", amount=0.18),
                    ],
                ),
                _op(
                    "fx", ref="delay", mix=0.12, bypass=False, style="Ping Pong", rate="1/8D", aux_rate="1/4"
                ),
                _op("fx_order", order=["Delay", "Reverb"]),
            ],
            options="clock",
        ),
        NEXUS: dict(
            scope="Use a patch with the layers and effects named by each example. For internal changes send edits in order. Use rack_from for a named starting sound, source for a file, or apply with track alone for the live instrument. Edit works on a private NEXUS copy and saves a fresh preset. Only an explicit variant replaces the starting sound. Plan never runs the edits.",
            inspect=dict(action="inspect", source="<your-preset.vstpreset>", fields=["graph_summary", "fx", "macros", "arp_choices"], trace="Morph"),
            split=dict(
                action="plan", source="<your-preset.vstpreset>",
                edits=[{"op": "route", "from": "osc:1", "to": "layer:2", "action": "connect"}],
            ),
            merge=dict(
                action="edit", source="<your-preset.vstpreset>",
                edits=[{"op": "route", "from": "layer:2", "to": "group:1"}],
            ),
            routing_notes="OSC connect keeps existing branches. Disconnect names a single destination. Set replaces the list. A layer feeds one group, main or new_group. Inspect routes for the current IDs.",
            create=dict(action="edit", source="<your-preset.vstpreset>", fields=["routes","oscillators"],
                edits=[dict(op="osc", action="add", layer=2, type="Wavetable", sample="Bell 1 A", pan=-13)]),
            layer=dict(action="plan", source="<your-preset.vstpreset>", edits=[
                dict(op="layer",action="add"),dict(op="route",**{"from":"layer:4","to":"new_group"})]),
            discover=dict(action="inspect",source="<your-preset.vstpreset>",fields=["matrix_sources","matrix_targets.layer:1","matrix_targets.group:2","matrix_curves"]),
            discover_notes="Inspect graph_summary for branches and merges, graph for all nodes, voices for sound sources, fx_params for knobs. Use matrix_targets for enabled modulation destinations. Reuse those names directly. Plan checks the request only.",
            order=dict(
                action="edit", source="<your-preset.vstpreset>",
                edits=[dict(op="fx", source_group=1, ref="Bucket Delay", action="move", index=0)],
            ),
            add=dict(
                action="plan", source="<your-preset.vstpreset>",
                edits=[dict(op="fx", group=3, type="Tube", action="insert", before="Phaser"),
                       dict(op="fx", group=3, ref="Tube #1", action="set", params={"Drive":53}),
                       dict(op="bind", source="M4", target="group:3.Tube#1.drive", amount=-39, polarity="bipolar", curve="soft")],
            ),
            move=dict(action="edit", source="<your-preset.vstpreset>", fields=["fx","matrix"], edits=[
                dict(op="fx", action="move", source_group=2, group=1, ref="Bucket Delay #1", index=0)]),
            fx_notes="Use group for the destination, source_group for a move or copy origin. Address by ref or zero-based index. Position with before, after or index. Move follows existing links unless follow_modulation=false. Copy transfers displayed controls. After insert, copy, replace or move, edit.fx_controls lists final refs, parameter names and modulation targets. Knob names such as DryWet can differ from matrix names such as mix.",
            independent=dict(
                action="plan", source="<your-preset.vstpreset>",
                edits=[
                    dict(op="arp", layer=1, enabled=True, mode="Up", rate="1/8"),
                    dict(op="arp", layer=2, enabled=True, mode="Down", rate="1/8T"),
                ],
            ),
            arp_notes="Main ARP takes priority. Set layer='main', enabled=false to hear the independent patterns. Rates include 1/16, 1/8T (triplet) and 1/4D (dotted). Inspect arp_choices for the live menu on an enabled ARP. Use copy_from or preset='16-2' with op=arp. action=arp lists or exports files separately.",
            macro_bind=dict(
                action="edit", source="<your-preset.vstpreset>",
                edits=[
                    dict(op="bind", source="Morph", targets={
                        "osc:1.volume": dict(amount=127, curve="hard"),
                        "osc:3.volume": dict(amount=-127, curve="soft"),
                    }),
                    dict(op="macro", macro=4, normalized=0.55),
                ],
            ),
            change_depth=dict(
                action="plan", source="<your-preset.vstpreset>", trace="Analog Chorus.mix", detail="brief",
                edits=[dict(op="bind", source="Rise", target="Analog Chorus.mix", amount=-39, polarity="bipolar")],
            ),
            macro_notes="bind edits a link. Signed amount, polarity, curve and enabled are independent of the macro knob value. unbind removes just that link. Use M1..M4 or a unique label. If a name overlaps a native source, source='LFO1' selects the LFO and macro='LFO1' selects the macro. Trace by M4 to disambiguate.",
            modulate=dict(action="edit",source="<your-preset.vstpreset>",trace=["Ribbon","LFO1","osc:3.volume"],edits=[
                dict(op="macro",macro=4,name="Ribbon"),
                dict(op="bind",source="Ribbon",target="osc:3.volume",amount=-48,curve="soft",polarity="bipolar"),
                dict(op="mod",source="LFO1",target="osc:3.volume",amount=21)]),
            panel_read=dict(action="params", track=tracks, options="panel"),
            panel=dict(action="params", track=tracks, parameters={
                "delay": {"mix": 32, "feedback": 49}, "reverb": {"mix": 54}, "amp": {"attack": -10},
                "au1": 85, "macro2": {"normalized": 0.36},
            }),
            replace_sound=dict(
                action="apply", track=tracks, rack_bank="<Library.json>",
                edits=[dict(op="variant", name="<entire sound explicitly requested>")],
            ),
            lookup=dict(action="bank", rack_bank="<Library.json>", rack_query={"osc:1": {"parallel": True}}),
            library="Use rack_bank=<your Library.json> and rack_from=<entry name>. Named banks are optional and supplied by the operator. inspect fields=['available_racks'] lists names on request.",
            listen=dict(
                action="audition", source="<your-preset.vstpreset>",
                variants=[dict(label="parallel"), dict(edits=[dict(op="arp", layer="main", enabled=True)])],
                notes=[dict(pitch=n, start_tick=0, duration_ticks=1900) for n in (60, 64, 67, 71)],
                bpm=120, duration_ticks=1920, tail_seconds=1,
            ),
            native_patterns=dict(action="arp", native=True, query="16-"),
            midi_files=dict(action="arp", layers={
                "layer:1": dict(rate="1/8", mode="Up", steps="xxxx xxxx xxxx xxxx", output="Up.mid"),
                "layer:2": dict(rate="1/16", mode="Down", steps=".x.x.xxx...x.x.x", output="Down.mid"),
            }),
            wire=dict(
                action="wire",source="<your-preset.vstpreset>",preview="ab",
                lanes=[[dict(type="Delay",ref="echo",mix=.24)],
                       [dict(type="Reverb",ref="room",mix=.28)],["Limiter"]],
                parallel=[1],
                macros={"Air":{"value":.3,"to":{"echo.mix":.43,"room.mix":-.18}}},
                gesture={"points":[[0,0],[960,1],[1920,.4]],"to":{"nexus.M1":[.25,.83],"fx.Air":[.8,.1]}},
            ),
            sends=dict(
                action="wire",
                voices={"A":dict(source="<your-preset.vstpreset>",fx=["Chorus"],to={"out":0,"space":-8}),
                        "B":dict(source="<second.vstpreset>",gain_db=-5,to={"out":0,"space":-15})},
                buses={"space":{"fx":[dict(type="Delay",mix=1),dict(type="Reverb",mix=.44)]}},
                fx=["Limiter"],preview=True,stems=True,
            ),
            wire_notes="Only for external Snap Heap. source accepts .fxp or .vstpreset. parallel=[1] joins lanes 1 and 2. Gesture points use local ticks. Use replay to keep cross-plug-in motion.",
            layer_sends=dict(
                action="wire", source="<your-preset.vstpreset>", layer_sends={"1":{"taps":-6.5},"2":{"mist":-9.5}},
                buses={"taps":{"fx":[dict(type="Delay",mix=1,params={"delay_time":.3125})]},
                       "mist":{"fx":[dict(type="Reverb",mix=1)]}},
                preview="ab",
            ),
            layer_scope="External wet returns from copies. Dry mix stays intact. Own patches need layer_gates mapping layer numbers to prewired volume macros that mute at zero.",
            wire_automation=dict(action="wire",automation_from="<output folder or performance.json>",start_tick=0),
            wire_controls=dict(action="wire",options="Delay"),
            wire_revise=dict(action="wire", replay="<prior output folder>", preview_lufs=-18,
                             edits=[dict(op="fx",action="bypass",ref="1")]),
            wire_reopen="Change only named voices/buses on replay. A new top-level gesture replaces prior motion.",
            wire_inspect=dict(action="inspect",wire="<fx.vstpreset>"),
            wire_insert=dict(action="apply",track=tracks,fx_plugin_id="<existing Snap Heap instance ID>",wire="<fx.vstpreset>"),
            wire_apply="Use the existing Snap Heap insert ID per track. Leaves the instrument untouched.",
            automation_notes="Builds a plan. Bind each node.stage to a current plugin ID. Unbound plans are validate_only.",
        ),
        SPIRE: dict(
            choices=dict(action="capabilities", track=tracks, query="osc1", options="slot1_Trg1"),
            controls=dict(
                action="params",
                track=tracks,
                query="osc1",
                parameters=[
                    dict(parameter_id="osc1_type", label="FM"),
                    dict(parameter_id="osc1_wave", label="Vocal 5"),
                    dict(parameter_id="osc1_ucnt", voices=6),
                    dict(parameter_id="osc1_wtmix", wt_mix=453),
                ],
            ),
            scope="Use options=<parameter title> for calibrated labels. Unmapped parameters still accept normalized.",
        ),
    }
    examples[SERUM]["bind_macro"] = _op(
        "bind", source="Macro 1", targets={"WT A.pos": 24, "Filter 1.cutoff": 18}
    )
    examples[VITAL]["bind_macro"] = _op(
        "bind", source="Macro 1", action="upsert", targets={"WT A.pos": 0.20, "Filter 1.Cutoff": 0.17}
    )
    examples[PP]["bind_macro"] = _op("bind", source="Macro 1", targets={"fx:1.mix": 0.18, "fx:2.mix": 0.08})
    from .synth_init import family

    selected = family(plugin) if plugin else None
    matched = {
        name: examples[key]
        for key, name in FAMILIES.items()
        if not selected or key == selected
    }
    cid = selected or SERUM
    fresh = dict(plugin=FAMILIES[cid], source="init")
    change = {
        SERUM: dict(edits=[serum[2]]),
        PP: dict(edits=examples[PP]["setup_from_empty"][:3]),
        SPIRE: dict(parameters=examples[SPIRE]["controls"]["parameters"]),
        VITAL: dict(edits=[examples[VITAL]["edits"][1]]),
        NEXUS: dict(edits=[_op("arp", layer=1, enabled=True, rate="1/32", gate=54)]),
    }[cid]
    answer = dict(
        status="ok",
        examples=matched,
        workflow=dict(
            init=dict(
                scope="Installed VST3 startup state. It can be customized. Omit source and track with plugin for a fresh instance. Reuse output as source to keep changes. Empty Phase Plant needs a generator and output.",
                save=dict(action="init", plugin=FAMILIES[cid]),
                inspect=dict(action="inspect", **fresh),
                edit=dict(action="edit", **fresh, **change),
                audition=dict(action="audition", **fresh, **change),
            ),
            target="track = ID, name, list, or @selected. For multiple outputs put {i} in the filename.",
            edit="Use edit with source and output to write only a new file. Use apply with track to edit Cubase.",
            state="detail=brief shows a compact view. fields=[] omits state, fields=['modules.Env0','fx'] picks exact keys. trace follows modulation. Optional revision checks the source, target_revision the live patch and plugin_id the instance.",
            restore=dict(
                action="restore",
                track="<original track>",
                source="<before.path>",
                plugin_id="<instance.plugin_id>",
            ),
            modes="Knobs: params + track, or params + source to write a new file. parameters accepts {title:display_value} for files. convert=true never writes. Structured edits use the synth state. Cubase inserts are separate.",
            try_edits="plan + source/track + edits is a dry run. edit + output + reload=true optionally reopens the saved file. reload_check + display_query reads that copy through VST3.",
            compare_files=dict(
                action="audition",
                variants=[
                    dict(source="A.vstpreset"),
                    dict(source="B.vstpreset"),
                    dict(source="C.vstpreset"),
                ],
                match_loudness=True,
                tail_seconds=2,
                sound_report=True,
                output="Comparison.wav",
            ),
            compare_audio=dict(
                action="audition",
                source="<new.vstpreset>",
                against="<old.vstpreset>",
                bpm=120,
                notes=[dict(pitch=60, position=0, length=360, velocity=90)],
                output="AB.wav",
            ),
            isolated=dict(
                open=dict(action="editor", track=tracks),
                capture=dict(action="editor_result", editor_session="<session>"),
                audition=dict(
                    action="audition", editor_session="<session>", editor_take="<take>", against="original"
                ),
                apply=dict(
                    action="apply",
                    track="<original track>",
                    editor_session="<session>",
                    editor_take="<take>",
                ),
                how="Use the named isolated editor for any controls. Save a take while open or close for the final copy. Never writes back automatically. Use output as source to transfer a sound.",
                midi="audition accepts part=name/id (current transport BPM or explicit bpm), scope=editor_selection, or notes=midi_read_notes result. One constant BPM. Use duration_ticks, tail_seconds or frames. Default two bars, matched levels, analyze=false skips hearing stats. against takes a file or original.",
            ),
        ),
    )
    if list(matched) == [FAMILIES[NEXUS]]:
        workflow = answer["workflow"]
        workflow["audition_midi"] = workflow.pop("isolated")["midi"]
        workflow["modes"] = "Use params for published knobs. Internal links use edits. External racks use wire."
    return answer
