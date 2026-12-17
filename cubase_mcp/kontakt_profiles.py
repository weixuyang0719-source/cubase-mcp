"""Provenance-tagged performance & control profiles for Kontakt 8 libraries.

Profile selection rules
- Prioritize CSS (Cinematic Studio Strings), SCS (Spitfire Chamber Strings), and NOIRE.
- Every profile entry carries explicit `provenance="library_profile"` so callers distinguish
  documented library behavior from live `host` readback, `file_metadata` (DSIN 0x79), or `observed` state.
- NEVER assume CC1 is dynamics for all libraries (e.g., NOIRE is velocity-driven; short-bow patches
  in CSS/SCS use velocity for note attack; unknown libraries stay explicitly `"unknown"`).
"""

from __future__ import annotations

from dataclasses import dataclass
import re
from typing import Any


@dataclass(frozen=True)
class KnownControlSpec:
    name: str
    role: str  # dynamics | expression | vibrato | sustain_pedal | sostenuto | soft_pedal | articulation | mic | tone
    mechanism: str  # midi_cc | velocity | keyswitch | host_automation
    cc: int | None = None
    control_path: str = ""
    applies_to: str = "all"  # all | longs | shorts
    notes: str = ""
    provenance: str = "library_profile"

    def to_dict(self, *, midi_channel: int | str = "unknown") -> dict[str, Any]:
        out: dict[str, Any] = {
            "name": self.name,
            "role": self.role,
            "mechanism": self.mechanism,
            "applies_to": self.applies_to,
            "control_path": self.control_path,
            "provenance": self.provenance,
        }
        if self.cc is not None:
            out["cc"] = self.cc
            out["midi_channel"] = midi_channel
            out["writable"] = True
        elif self.mechanism == "velocity":
            out["writable"] = True
        elif self.mechanism == "keyswitch":
            out["midi_channel"] = midi_channel
            out["writable"] = True
        else:
            out["writable"] = None  # Host automation writability confirmed via plugin_parameters_read
        if self.notes:
            out["notes"] = self.notes
        return out


@dataclass(frozen=True)
class LibraryProfile:
    profile_id: str
    library_name: str
    snpids: tuple[str, ...]
    title_patterns: tuple[str, ...]
    dynamics_for_longs: str
    dynamics_for_shorts: str
    expression_control: str
    cc1_is_dynamics: bool
    controls: tuple[KnownControlSpec, ...]
    keyswitch_range_note: str | None = None
    snapshot_note: str | None = None

    def match_score(self, *, snpid: str | None = None, library: str | None = None,
                    title: str | None = None, path: str | None = None) -> int:
        score = 0
        if snpid and snpid.upper() in self.snpids:
            score += 100
        hay = " ".join(s for s in (library, title, path) if s)
        for pat in self.title_patterns:
            if re.search(pat, hay, re.IGNORECASE):
                score += 50
                break
        return score

    def is_short_patch(self, name: str | None) -> bool:
        if not name:
            return False
        return bool(re.search(
            r"\b(short|staccato|staccatissimo|spiccato|pizzicato|pizz|col\s*legno|bartok|sforzando|sfz|brushed)\b",
            name,
            re.IGNORECASE,
        ))

    def to_summary(self, *, instrument_name: str | None = None,
                   midi_channel: int | str = "unknown") -> dict[str, Any]:
        is_short = self.is_short_patch(instrument_name)
        dyn = self.dynamics_for_shorts if is_short else self.dynamics_for_longs
        return {
            "profile_id": self.profile_id,
            "library_name": self.library_name,
            "provenance": "library_profile",
            "patch_articulation_hint": "short" if is_short else "long_or_general",
            "dynamics_control": dyn,
            "expression_control": self.expression_control,
            "cc1_is_dynamics": (self.cc1_is_dynamics and not is_short),
            "keyswitch_range": self.keyswitch_range_note or "none",
            "controls": [c.to_dict(midi_channel=midi_channel) for c in self.controls
                         if not (is_short and c.applies_to=="longs")],
            "scope": "Factory defaults, subject to patch and user mapping. No MIDI Learn or knob movements.",
            "snapshot_note": self.snapshot_note,
        }


_CSS_PROFILE = LibraryProfile(
    profile_id="css",
    library_name="Cinematic Studio Strings",
    snpids=("079",),
    title_patterns=(r"\bcinematic\s+studio\s+strings\b", r"\bcss\b"),
    dynamics_for_longs="CC1 (Mod Wheel)",
    dynamics_for_shorts="Note Velocity (staccato/spiccato/pizz/sfz); CC11 scales overall volume",
    expression_control="CC11 (Expression)",
    cc1_is_dynamics=True,
    keyswitch_range_note="Use the key labels in the active CSS patch, or its configurable keyswitch CC (default 58).",
    controls=(
        KnownControlSpec(
            name="Dynamics",
            role="dynamics",
            mechanism="midi_cc",
            cc=1,
            applies_to="longs",
            control_path="midi_add_controls / midi_edit_controls (cc=1 on slot midi_channel)",
            notes="Crossfades dynamic layers on sustains, legato, tremolo, trills, harmonics.",
        ),
        KnownControlSpec(
            name="Short Articulation Attack / Legato Speed",
            role="dynamics",
            mechanism="velocity",
            applies_to="shorts",
            control_path="midi_add_notes / midi_edit_notes (velocity 1..127)",
            notes="Controls short-bow dynamics; on legato notes, velocity selects portamento/slow/medium/fast transition.",
        ),
        KnownControlSpec(
            name="Expression",
            role="expression",
            mechanism="midi_cc",
            cc=11,
            applies_to="all",
            control_path="midi_add_controls / midi_edit_controls (cc=11 on slot midi_channel)",
            notes="Secondary overall volume/trim multiplier; preserve alongside CC1.",
        ),
        KnownControlSpec(
            name="Vibrato crossfade", role="vibrato", mechanism="midi_cc",
            cc=2, applies_to="longs", control_path="midi_add_controls / midi_edit_controls",
            notes="Default in CSS Config where the active articulation supports vibrato.",
        ),
        KnownControlSpec(
            name="Portamento volume", role="tone", mechanism="midi_cc",
            cc=5, applies_to="longs", control_path="midi_add_controls / midi_edit_controls",
            notes="CSS Config. Distinct from the velocity threshold that triggers slides.",
        ),
        KnownControlSpec(
            name="Short type", role="articulation", mechanism="midi_cc",
            cc=1, applies_to="shorts", control_path="midi_add_controls / midi_edit_controls",
            notes="On the Staccato tile the wheel can select the short type. Do not treat this as a sustain swell.",
        ),
        KnownControlSpec(
            name="Articulation CC", role="articulation", mechanism="midi_cc",
            cc=58, applies_to="all", control_path="midi_add_controls / midi_edit_controls",
            notes="CSS Config default. Values select articulations or modes. Avoid duplicating an Expression Map switch.",
        ),
        KnownControlSpec(
            name="Articulation Keyswitches",
            role="articulation",
            mechanism="keyswitch",
            applies_to="all",
            control_path="midi_add_notes (low-octave keyswitch notes on slot midi_channel)",
            notes="Use the current patch's labels. Switch velocity can select legato mode or short type.",
        ),
    ),
)

_SCS_PROFILE = LibraryProfile(
    profile_id="scs",
    library_name="Spitfire Chamber Strings",
    snpids=("058",),
    title_patterns=(
        r"\bspitfire(?:\s+audio)?\s+chamber\s+strings\b",
        r"\bscs\s+[a-z]\s*[-–]",
        r"\bscs\b.*\b(violins?|violas?|cellos?|cell[io]|basses?|ensemble)\b",
    ),
    dynamics_for_longs="CC1 (Dynamics / Mod Wheel)",
    dynamics_for_shorts="Note Velocity (for Short Staccato / Spiccato / Pizzicato / Col Legno)",
    expression_control="CC11 (Expression)",
    cc1_is_dynamics=True,
    keyswitch_range_note="Check the selected patch. UACC via CC32 only when enabled.",
    controls=(
        KnownControlSpec(
            name="Dynamics",
            role="dynamics",
            mechanism="midi_cc",
            cc=1,
            applies_to="longs",
            control_path="midi_add_controls / midi_edit_controls (cc=1 on slot midi_channel)",
            notes="Primary dynamic crossfade on Long / Legato / Tremolo patches.",
        ),
        KnownControlSpec(
            name="Short Articulation Dynamics",
            role="dynamics",
            mechanism="velocity",
            applies_to="shorts",
            control_path="midi_add_notes / midi_edit_notes (velocity 1..127)",
            notes="Note velocity by default. The CC Mapped Vel option can transfer this to the dynamics controller.",
        ),
        KnownControlSpec(
            name="Expression",
            role="expression",
            mechanism="midi_cc",
            cc=11,
            applies_to="all",
            control_path="midi_add_controls / midi_edit_controls (cc=11 on slot midi_channel)",
            notes="Overall instrument volume trim.",
        ),
        KnownControlSpec(
            name="Vibrato",
            role="vibrato",
            mechanism="midi_cc",
            cc=21,
            applies_to="longs",
            control_path="midi_add_controls / midi_edit_controls (cc=21 on slot midi_channel)",
            notes="Crossfades non-vibrato to vibrato on supported long patches.",
        ),
        KnownControlSpec(
            name="Articulation Keyswitches",
            role="articulation",
            mechanism="keyswitch",
            applies_to="all",
            control_path="midi_add_notes (keyswitches on slot midi_channel; UACC CC32 if enabled)",
            notes="Single-articulation individual patches (e.g. Short Staccato) do not require keyswitches.",
        ),
    ),
)

_NOIRE_PROFILE = LibraryProfile(
    profile_id="noire",
    library_name="NOIRE",
    snpids=("K07",),
    title_patterns=(r"\bnoire\b",),
    dynamics_for_longs="Note Velocity (acoustic piano — CC1 is NOT dynamics)",
    dynamics_for_shorts="Note Velocity (acoustic piano — CC1 is NOT dynamics)",
    expression_control="Host Automation (Tone / Color / Reverb / Delay via NKS DSIN 0x79) + Note Velocity",
    cc1_is_dynamics=False,
    keyswitch_range_note="None (full 88-key piano playable range A-1..C7 in Cubase C3=60)",
    snapshot_note="NOIRE snapshots (.nksn) are paired strictly to either NOIRE Pure.nki or NOIRE Felt.nki.",
    controls=(
        KnownControlSpec(
            name="Piano Dynamics (Velocity)",
            role="dynamics",
            mechanism="velocity",
            applies_to="all",
            control_path="midi_add_notes / midi_edit_notes (velocity 1..127)",
            notes="Do NOT use CC1 for piano dynamics in NOIRE.",
        ),
        KnownControlSpec(
            name="Sustain Pedal (Damper)",
            role="sustain_pedal",
            mechanism="midi_cc",
            cc=64,
            applies_to="all",
            control_path="midi_add_controls / midi_edit_controls (CC64). Half-pedal response depends on settings.",
        ),
        KnownControlSpec(
            name="Tone / Reverb / Delay (NKS Host Parameters)",
            role="tone",
            mechanism="host_automation",
            applies_to="all",
            control_path="plugin_parameters_set / automation_edit(target='plugin_parameter')",
            notes="Published on Kontakt Host Automation IDs (see DSIN 0x79 NKS map & plugin_parameters_read).",
        ),
    ),
)

PROFILES: tuple[LibraryProfile, ...] = (_CSS_PROFILE, _SCS_PROFILE, _NOIRE_PROFILE)


def match_library_profile(
    *,
    snpid: str | None = None,
    library: str | None = None,
    title: str | None = None,
    path: str | None = None,
) -> LibraryProfile | None:
    """Return the highest-confidence curated library profile, or None for generic/unknown libraries."""
    best: LibraryProfile | None = None
    best_score = 0
    for prof in PROFILES:
        sc = prof.match_score(snpid=snpid, library=library, title=title, path=path)
        if sc > best_score:
            best_score = sc
            best = prof
    return best


def generic_unknown_profile() -> dict[str, Any]:
    """Explicitly report unknown dynamics/expression for unprofiled libraries (never assume CC1)."""
    return {
        "profile_id": None,
        "library_name": None,
        "provenance": "unknown",
        "patch_articulation_hint": "unknown",
        "dynamics_control": "unknown",
        "expression_control": "unknown",
        "cc1_is_dynamics": None,
        "keyswitch_range": "unknown",
        "controls": [],
        "note": (
            "No library-specific CC/keyswitch profile is verified for this instrument. "
            "Use published Host Automation controls (from plugin_parameters_read / NKS map) or verify MIDI CC in Kontakt."
        ),
    }
