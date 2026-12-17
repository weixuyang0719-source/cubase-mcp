"""One rule set for "is this old plugin_id / mixer channel ID still the object it named?" (review 2026-12-17).

What the bridge gives (D150): a plug-in's node and controller tokens are process ADDRESSES. Cubase reuses them: the
D150 records show two different plug-ins on different tracks with the same node token, and same-class plug-ins
reusing the whole (node, controller) pair. There is no generation counter. So:

- A node token alone is never identity. A slot whose node equals the id's node but whose controller differs is
  AMBIGUOUS (re-bound controller of the same instance, or a destroyed instance whose address was reused): an old
  plugin_id is never followed there. The current occupant is reported so the caller can choose it explicitly.
- The full (node, controller) pair, plus no known class conflict, on a channel that is proven to be the same channel,
  is the strongest evidence this API offers for "same instance, other slot". It is evidence, not proof: an instance
  destroyed and re-created with both addresses reused is indistinguishable without a native generation.
- A mixer channel token counts up for the whole Cubase session, so a channel ID that is still listed is the same
  channel. A channel ID that is gone was either re-issued (project de-activated and re-activated) or its channel was
  deleted. A same-named channel says nothing by itself, also not after an observed re-activation (cross-project
  review 2026-12-17: the track may have been deleted and another created under its name meanwhile, or renamed while
  a new track took the old name). A gone channel ID is mapped to a current one only through the PROJECT TRACK it
  was natively joined to (inspect_project_track_mixer_identity): the facade remembers "channel ID -> track ref"
  whenever such a join was read anyway, and when the ID turns out to be gone after an observed re-activation it asks
  Cubase once which channel that track has now. No remembered track, or the track is gone: no mapping.
- A name candidate can identify a current option to show. It must never authorize automatic relocation of
  an old handle. Even both addresses can be reused on a different track.

Everything here is bookkeeping on values already read; it never issues a request.
"""
from __future__ import annotations

from collections.abc import Iterable, Mapping

# project.id ("pid.thread.root") -> how many times this server saw that project stop being the active one.
_DEACTIVATIONS: dict[str, int] = {}
# channel ID -> (de-activation count of its project when the ID was first listed, role then)
_CHANNEL_FIRST_SEEN: dict[str, tuple[int, str | None]] = {}
_CHANNEL_FIRST_SEEN_MAX = 16384
# channel ID -> project track ref Cubase natively joined it to (the only evidence that survives an ID re-issue).
_CHANNEL_TRACK: dict[str, str] = {}
_CHANNEL_TRACK_MAX = 4096
# (project.id, track ref) -> the channel ID that join last returned (to retire an older ID of a reused track ref).
_TRACK_LATEST: dict[tuple[str, str], str] = {}
# old channel ID -> current channel ID, recorded ONLY by confirm_reissue (native track join). A translation table
# entry (facade._CHANNEL_ID_REMAP) that is not backed by this is not followed.
_REISSUED: dict[str, str] = {}


def _project_of(channel_id: str) -> str | None:
    parts = channel_id.split(".") if isinstance(channel_id, str) else []
    return ".".join(parts[:3]) if len(parts) == 4 else None


def note_project_deactivated(project_id: str | None) -> None:
    if isinstance(project_id, str) and project_id:
        _DEACTIVATIONS[project_id] = _DEACTIVATIONS.get(project_id, 0) + 1


def note_channels(channels: Iterable[Mapping] | None) -> None:
    """Record when each listed channel ID was FIRST seen (never refreshed: age is the evidence)."""
    for ch in channels or ():
        cid = ch.get("id") if isinstance(ch, Mapping) else None
        if not isinstance(cid, str) or cid in _CHANNEL_FIRST_SEEN:
            continue
        proj = _project_of(cid)
        if proj is None:
            continue
        if len(_CHANNEL_FIRST_SEEN) >= _CHANNEL_FIRST_SEEN_MAX:
            _CHANNEL_FIRST_SEEN.pop(next(iter(_CHANNEL_FIRST_SEEN)))
        role = ch.get("role")
        _CHANNEL_FIRST_SEEN[cid] = (_DEACTIVATIONS.get(proj, 0), role if isinstance(role, str) else None)


def note_track_channel(channel_id: str | None, track_ref: str | None) -> None:
    """Remember that Cubase natively joined project track `track_ref` to mixer channel `channel_id` (a join the
    caller read anyway). Call only with the result of inspect_project_track_mixer_identity or an equivalent
    native link, never with a name match."""
    proj = _project_of(channel_id) if isinstance(channel_id, str) else None
    if proj is None or not isinstance(track_ref, str) or not track_ref:
        return
    era = _DEACTIVATIONS.get(proj, 0)
    if channel_id not in _CHANNEL_FIRST_SEEN:
        if len(_CHANNEL_FIRST_SEEN) >= _CHANNEL_FIRST_SEEN_MAX:
            _CHANNEL_FIRST_SEEN.pop(next(iter(_CHANNEL_FIRST_SEEN)))
        _CHANNEL_FIRST_SEEN[channel_id] = (era, None)
    prev = _TRACK_LATEST.get((proj, track_ref))
    if prev is not None and prev != channel_id:
        seen = _CHANNEL_FIRST_SEEN.get(prev)
        if seen is None or seen[0] >= era:
            # Same activation, same track ref, another channel: IDs are not re-issued while a project stays active,
            # so the earlier track was deleted and its ref reused. The earlier ID has no track any more.
            _CHANNEL_TRACK.pop(prev, None)
    if (proj, track_ref) not in _TRACK_LATEST and len(_TRACK_LATEST) >= _CHANNEL_TRACK_MAX:
        _TRACK_LATEST.pop(next(iter(_TRACK_LATEST)))
    _TRACK_LATEST[(proj, track_ref)] = channel_id
    if channel_id not in _CHANNEL_TRACK and len(_CHANNEL_TRACK) >= _CHANNEL_TRACK_MAX:
        dropped = next(iter(_CHANNEL_TRACK))
        _CHANNEL_TRACK.pop(dropped)
        _REISSUED.pop(dropped, None)
    _CHANNEL_TRACK[channel_id] = track_ref


def proven_reissue(old_channel_id: str) -> str | None:
    """The channel ID `old_channel_id` was natively confirmed to have been re-issued as, or None."""
    return _REISSUED.get(old_channel_id)


def _drop_channel(cid: str) -> None:
    _CHANNEL_FIRST_SEEN.pop(cid, None)
    _CHANNEL_TRACK.pop(cid, None)
    _REISSUED.pop(cid, None)


def forget_channels(channel_ids: Iterable[str]) -> None:
    gone = set(channel_ids)
    for cid in gone:
        _drop_channel(cid)
    for old in [o for o, new in _REISSUED.items() if new in gone]:
        # The channel the old ID was re-issued as is gone, so is everything the old ID could name.
        _REISSUED.pop(old, None)
        _CHANNEL_TRACK.pop(old, None)
    for key in [k for k, cid in _TRACK_LATEST.items() if cid in gone]:
        _TRACK_LATEST.pop(key, None)


def forget_project(project_id_or_root_marker: str, *, by_root: bool = False) -> None:
    """Drop the records of one project (project.id), or of every project with that root token (by_root)."""
    if by_root:
        marker = f".{project_id_or_root_marker}"
        hit = lambda proj: proj.endswith(marker)  # noqa: E731
    else:
        hit = lambda proj: proj == project_id_or_root_marker  # noqa: E731
    for proj in [p for p in _DEACTIVATIONS if hit(p)]:
        _DEACTIVATIONS.pop(proj, None)
    for table in (_CHANNEL_FIRST_SEEN, _CHANNEL_TRACK, _REISSUED):
        for cid in [c for c in table if (p := _project_of(c)) is not None and hit(p)]:
            table.pop(cid, None)
    for key in [k for k in _TRACK_LATEST if hit(k[0])]:
        _TRACK_LATEST.pop(key, None)


def reset() -> None:
    _DEACTIVATIONS.clear()
    _CHANNEL_FIRST_SEEN.clear()
    _CHANNEL_TRACK.clear()
    _TRACK_LATEST.clear()
    _REISSUED.clear()


# Reasons a gone channel ID is NOT translated (stable codes; the facade words them for the model).
NEVER_SEEN = "channel_id_never_listed_by_this_server"
NOT_REACTIVATED = "channel_removed_no_project_reactivation_observed"
IDS_SURVIVED = "channel_removed_other_ids_of_that_age_still_valid"
NO_UNIQUE_NAME = "no_single_channel_of_that_name"
ROLE_CHANGED = "same_name_channel_has_another_role"
REISSUED = "project_reactivation_observed_same_project_track_native_join"
NO_TRACK_EVIDENCE = "no_native_project_track_join_remembered_for_that_channel_id"
TRACK_JOIN_NEEDED = "ask_cubase_which_channel_the_remembered_project_track_has_now"
TRACK_GONE = "remembered_project_track_no_longer_joined_to_a_listed_channel"
TRACK_REUSED = "remembered_project_track_ref_now_names_a_channel_that_existed_beside_the_old_id"
NAME_CANDIDATE = "project_reactivation_observed_unique_name_and_role_candidate_only"
# Reasons that mean "the project WAS re-activated, but which current channel the old ID is cannot be proven".
UNPROVEN_AFTER_REACTIVATION = frozenset({NO_TRACK_EVIDENCE, TRACK_JOIN_NEEDED, TRACK_GONE, TRACK_REUSED,
                                         NO_UNIQUE_NAME, ROLE_CHANGED})


def _reissue_possible(old_channel_id: str, channels: Iterable[Mapping]) -> str | None:
    """None when the gone `old_channel_id` MAY have been re-issued (observed re-activation, no ID of its age
    survived); else the reason it was not."""
    seen = _CHANNEL_FIRST_SEEN.get(old_channel_id)
    proj = _project_of(old_channel_id)
    if seen is None or proj is None:
        return NEVER_SEEN
    if _DEACTIVATIONS.get(proj, 0) <= seen[0]:
        # The project stayed active since the ID was issued: IDs are not re-issued then, the channel is gone.
        return NOT_REACTIVATED
    for ch in channels:
        other = _CHANNEL_FIRST_SEEN.get(ch.get("id"))
        if other is not None and other[0] <= seen[0]:
            # A channel ID as old as the requested one is still valid, so that generation of IDs was not re-issued.
            return IDS_SURVIVED
    return None


def reissue_track(old_channel_id: str, channels: list[Mapping]) -> tuple[str | None, str]:
    """(track ref to ask Cubase about, TRACK_JOIN_NEEDED) when the gone `old_channel_id` may have been re-issued and
    a native track join was remembered for it; (None, reason) otherwise. No request."""
    why = _reissue_possible(old_channel_id, channels)
    if why is not None:
        return None, why
    ref = _CHANNEL_TRACK.get(old_channel_id)
    return (ref, TRACK_JOIN_NEEDED) if ref else (None, NO_TRACK_EVIDENCE)


def confirm_reissue(old_channel_id: str, joined_channel_id: str | None,
                    channels: list[Mapping]) -> tuple[str | None, str]:
    """`joined_channel_id` is what Cubase's native track join returned just now for reissue_track()'s ref.
    (it, REISSUED) when that proves the old ID's channel lives on under it; (None, reason) otherwise."""
    seen = _CHANNEL_FIRST_SEEN.get(old_channel_id)
    ref = _CHANNEL_TRACK.get(old_channel_id)
    if seen is None or not ref:
        return None, NO_TRACK_EVIDENCE
    row = next((ch for ch in channels if ch.get("id") == joined_channel_id), None)
    if (not isinstance(joined_channel_id, str) or row is None or joined_channel_id == old_channel_id
            or _project_of(joined_channel_id) != _project_of(old_channel_id)):
        return None, TRACK_GONE
    now = _CHANNEL_FIRST_SEEN.get(joined_channel_id)
    if now is not None and now[0] <= seen[0]:
        # That channel ID was already listed in the old ID's own activation, so it is another channel.
        return None, TRACK_REUSED
    role = row.get("role")
    if seen[1] and isinstance(role, str) and role != seen[1]:
        return None, ROLE_CHANGED
    _REISSUED[old_channel_id] = joined_channel_id
    note_channels([row])
    note_track_channel(joined_channel_id, ref)
    return joined_channel_id, REISSUED


def name_candidate(old_channel_id: str, name: str | None, channels: list[Mapping]) -> tuple[str | None, str]:
    """A CANDIDATE only, for a gone channel ID that never had a native track join (Group/FX/output channels): the
    single channel of the remembered name and role after an observed re-activation. Never a mapping by itself: the
    caller may offer the current option by name but must not automatically use it as the old object."""
    if not name or old_channel_id in _CHANNEL_TRACK:
        return None, NO_UNIQUE_NAME if old_channel_id in _CHANNEL_TRACK else NEVER_SEEN
    why = _reissue_possible(old_channel_id, channels)
    if why is not None:
        return None, why
    seen = _CHANNEL_FIRST_SEEN[old_channel_id]
    hits = [ch for ch in channels if ch.get("name") == name]
    if len(hits) != 1:
        return None, NO_UNIQUE_NAME
    role = hits[0].get("role")
    if seen[1] and isinstance(role, str) and role != seen[1]:
        return None, ROLE_CHANGED
    return hits[0]["id"], NAME_CANDIDATE


def instance_conflict(old_node: str, old_controller: str, new_node: str | None, new_controller: str | None, *,
                      old_class: str | None = None, new_class: str | None = None) -> str | None:
    """None when (new_node, new_controller[, class]) may be the instance the old id named; else why not."""
    if not new_node or not new_controller:
        return "identity_unreadable"
    if new_node != old_node:
        return "different_node"
    if new_controller != old_controller:
        return "same_node_other_controller_ambiguous"
    if (isinstance(old_class, str) and old_class and isinstance(new_class, str) and new_class
            and old_class.upper() != new_class.upper()):
        return "same_tokens_other_class"
    return None
