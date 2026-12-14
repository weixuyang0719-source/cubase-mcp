"""Closed-loop mixing & mastering target diagnostics for live Cubase metering (Ticket 6 b50f+).

Evaluates live channel peak/clip readings and Main Mix LUFS / True Peak against real streaming &
broadcast targets (EBU R128 / ITU-R BS.1770-4 / Spotify / Apple Music / Club) and outputs exact
suggested dB gain adjustments so LLM agents can mix iteratively without guesswork.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import Any, Literal

LoudnessTargetProfile = Literal[
    "spotify",
    "apple_music",
    "youtube",
    "club",
    "ebu_r128",
    "film",
    "tracking_headroom",
]


# Blind d6: natural names for the same targets (target_profile='streaming' was refused).
PROFILE_ALIASES: dict[str, LoudnessTargetProfile] = {
    "streaming": "spotify", "tidal": "spotify", "amazon": "spotify", "apple": "apple_music",
    "broadcast": "ebu_r128", "ebu": "ebu_r128", "r128": "ebu_r128", "cinema": "film", "tv": "film",
    "headroom": "tracking_headroom", "premaster": "tracking_headroom", "mixbus": "tracking_headroom",
    "edm": "club", "loud": "club",
}
# Schema-visible alias (blind d6 sent 'streaming'); the rest of PROFILE_ALIASES is accepted by canonical_profile only.
LoudnessProfileAlias = Literal["streaming"]


def canonical_profile(name: str | None) -> LoudnessTargetProfile | None:
    if name is None:
        return None
    key = str(name).strip().casefold().replace("-", "_").replace(" ", "_")
    return PROFILE_ALIASES.get(key, key)  # type: ignore[return-value]


@dataclass(frozen=True)
class LoudnessTarget:
    name: str
    integrated_lufs: float
    tolerance_lu: float
    max_true_peak_dbtp: float
    channel_headroom_peak_dbfs: float
    notes: str


TARGETS: dict[LoudnessTargetProfile, LoudnessTarget] = {
    "spotify": LoudnessTarget("Spotify / Streaming (-14 LUFS)", -14.0, 1.0, -1.0, -6.0, "Spotify/Tidal loudness normalization target."),
    "apple_music": LoudnessTarget("Apple Music Sound Check (-16 LUFS)", -16.0, 1.0, -1.0, -6.0, "Apple Music Sound Check target."),
    "youtube": LoudnessTarget("YouTube (-14 LUFS)", -14.0, 1.0, -1.0, -6.0, "YouTube loudness normalization ceiling."),
    "club": LoudnessTarget("Club / Electronic Master (-9 LUFS)", -9.0, 1.5, -0.5, -3.0, "Competitive loud club/EDM master."),
    "ebu_r128": LoudnessTarget("EBU R128 Broadcast (-23 LUFS)", -23.0, 0.5, -1.0, -6.0, "European broadcast standard."),
    "film": LoudnessTarget("Film / Cinema (-24 LUFS)", -24.0, 1.5, -2.0, -6.0, "Wide dynamic range film/TV mix."),
    "tracking_headroom": LoudnessTarget("Pre-Master / Mixbus Headroom (-18 LUFS)", -18.0, 2.0, -6.0, -6.0, "Safe mixbus headroom before mastering limiter."),
}


def diagnose_mix_meters(
    *,
    target_profile: LoudnessTargetProfile = "spotify",
    channel_meters: dict[str, Any] | None = None,
    master_loudness: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """Compute actionable mix/master diagnostics and exact dB trim suggestions from live readings."""
    if target_profile not in TARGETS:
        raise ValueError(f"Unknown target_profile {target_profile!r}. Supported: {', '.join(sorted(TARGETS))}.")
    spec = TARGETS[target_profile]
    findings: list[dict[str, Any]] = []
    hot_channels: list[dict[str, Any]] = []
    clipping_channels: list[str] = []

    if isinstance(channel_meters, dict):
        for row in channel_meters.get("channels") or []:
            if not isinstance(row, dict):
                continue
            ch = str(row.get("channel") or row.get("track_id") or "unknown")
            if row.get("availability") != "live":
                continue
            peak_db = row.get("peak_db")
            if row.get("clip") is True:
                clipping_channels.append(ch)
                findings.append({
                    "severity": "critical",
                    "scope": ch,
                    "issue": "channel_clipping",
                    "action": f"Reduce channel {ch} fader or pre_gain by at least 3-6 dB via `mixer_edit`.",
                })
            elif isinstance(peak_db, (int, float)) and peak_db > spec.channel_headroom_peak_dbfs:
                trim_db = round(spec.channel_headroom_peak_dbfs - float(peak_db), 2)
                hot_channels.append({"channel": ch, "peak_db": peak_db, "suggested_trim_db": trim_db})

    master_summary: dict[str, Any] = {"evaluated": False}
    if isinstance(master_loudness, dict):
        avail = master_loudness.get("availability")
        if avail != "live":
            master_summary = {
                "evaluated": False,
                "availability": avail,
                "reason": master_loudness.get("availability_reason"),
                "hint": (
                    "Start playback (`transport_control(action='play')`), ensure Cubase's Loudness Meter is enabled, "
                    "and sample `mixer_meters_read` twice within 500 ms for corroborated live readings."
                ),
            }
        else:
            lufs = master_loudness.get("integrated_lufs")
            short_term = master_loudness.get("short_term_lufs")
            tp = master_loudness.get("true_peak_dbtp")
            ref_lufs = lufs if isinstance(lufs, (int, float)) else short_term
            suggested_master_trim_db = None
            lufs_status = "unknown"
            if isinstance(ref_lufs, (int, float)):
                delta = round(spec.integrated_lufs - float(ref_lufs), 2)
                suggested_master_trim_db = delta
                if abs(delta) <= spec.tolerance_lu:
                    lufs_status = "on_target"
                elif delta < 0:
                    lufs_status = "too_loud"
                    findings.append({
                        "severity": "warning",
                        "scope": "master",
                        "issue": f"Master is {abs(delta):.1f} LU louder than {spec.name}.",
                        "suggested_trim_db": delta,
                    })
                else:
                    lufs_status = "too_quiet"
                    findings.append({
                        "severity": "info",
                        "scope": "master",
                        "issue": f"Master is {delta:.1f} LU quieter than {spec.name}.",
                        "suggested_trim_db": delta,
                    })
            tp_status = "unknown"
            if isinstance(tp, (int, float)):
                if float(tp) > spec.max_true_peak_dbtp:
                    tp_over = round(float(tp) - spec.max_true_peak_dbtp, 2)
                    tp_status = "exceeds_ceiling"
                    findings.append({
                        "severity": "critical",
                        "scope": "master",
                        "issue": f"True Peak {tp:.2f} dBTP exceeds ceiling {spec.max_true_peak_dbtp:.1f} dBTP by {tp_over:.2f} dB.",
                        "action": "Lower master limiter output ceiling or reduce mixbus gain before export.",
                    })
                else:
                    tp_status = "within_ceiling"
            master_summary = {
                "evaluated": True,
                "availability": "live",
                "integrated_lufs": lufs,
                "short_term_lufs": short_term,
                "true_peak_dbtp": tp,
                "lufs_status": lufs_status,
                "true_peak_status": tp_status,
                "suggested_master_gain_delta_db": suggested_master_trim_db,
            }

    return {
        "target_profile": target_profile,
        "target_spec": {
            "name": spec.name,
            "integrated_lufs": spec.integrated_lufs,
            "tolerance_lu": spec.tolerance_lu,
            "max_true_peak_dbtp": spec.max_true_peak_dbtp,
            "channel_headroom_peak_dbfs": spec.channel_headroom_peak_dbfs,
        },
        "clipping_channels": clipping_channels,
        "hot_channels": hot_channels,
        "master": master_summary,
        "findings": findings,
        "ready_for_export": (
            not clipping_channels
            and master_summary.get("evaluated") is True
            and master_summary.get("lufs_status") == "on_target"
            and master_summary.get("true_peak_status") == "within_ceiling"
        ),
    }
