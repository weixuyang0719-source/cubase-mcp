"""Published Vital 1.5.5 VST3 parameter families, measured in the SDK lab.

The 64 * 5 controller IDs are not contiguous across modulation slots.
The four Macros and all five fields of each slot are checked by ID, not
by potentially user-edited labels. Unknown versions keep the old fallback.
"""

import re
import struct

AMOUNTS = (
    49777,
    50609,
    50671,
    50676,
    50702,
    50707,
    50733,
    50738,
    50764,
    49622,
    49648,
    49653,
    49679,
    49684,
    49710,
    49715,
    49741,
    49746,
    49772,
    49803,
    49808,
    49834,
    49839,
    49865,
    49870,
    50547,
    50552,
    50578,
    50583,
    50614,
    50640,
    50645,
    52655,
    52660,
    52686,
    52691,
    52717,
    52722,
    52748,
    52753,
    53430,
    53435,
    53461,
    53466,
    53492,
    53497,
    53523,
    53528,
    53554,
    53559,
    53585,
    53590,
    53616,
    53621,
    53647,
    53652,
    53678,
    53683,
    53709,
    53714,
    54391,
    54396,
    54422,
    54427,
)
SLOT_KEYS = {base + i: n for n, base in enumerate(AMOUNTS, 1) for i in range(5)}
MACRO_KEYS = {49618 + i: i + 1 for i in range(4)}
# Confirmed non-slot, non-Macro scalar controllers. Do not extrapolate
# from the 1.5.5 table to new IDs, MIDI emulation, or wheel controllers.
BASES = (
    48,
    1567,
    1598,
    1629,
    1660,
    1691,
    1722,
    1753,
    1784,
    1815,
    48625,
    48656,
    48687,
    48718,
    48749,
    48780,
    48811,
    48842,
    48873,
    48904,
    49586,
    49617,
    50769,
    50795,
    50826,
    51508,
    51539,
    51570,
    51601,
    51632,
    51663,
    51694,
    51725,
    51756,
    51787,
    52469,
    52500,
    52531,
    52562,
    52593,
    52624,
    54453,
    54484,
    54515,
    54546,
    54577,
    54608,
)
FIXED = {n + i for n in BASES for i in range({49617: 1, 50769: 5, 54608: 5}.get(n, 10))} - {51697, 51698}


def protected(prior, inventory):
    """Skip occupied slot parameters only when the tool itself picks an unused slot."""
    if prior.get("version") != "1.5.5":
        return set()
    return {
        SLOT_KEYS[r["parameter_id"]]
        for r in inventory.get("automated_parameters", []) or []
        if r.get("parameter_id") in SLOT_KEYS and r.get("point_count") != 0
    }


def _edges(state, slot=None, macro=None):
    """Include the depth of another modulation and links via another Macro."""
    links = state.get("modulations", {})
    todo = [("slot", slot)] if slot else [("macro", macro)]
    seen = set()
    out = []
    while todo:
        key = todo.pop()
        if key in seen:
            continue
        seen.add(key)
        kind, n = key
        if kind == "macro":
            for i, row in links.items():
                if row.get("source") == f"macro_control_{n}":
                    todo.append(("slot", int(i)))
            continue
        row = links.get(str(n), {})
        src, dst = row.get("source"), row.get("destination")
        out.append((n, src, dst))
        if not dst:
            continue
        if m := re.fullmatch(r"modulation_(\d+)_.+", dst):
            todo.append(("slot", int(m[1])))
        elif m := re.fullmatch(r"macro_control_(\d+)", dst):
            todo.append(("macro", int(m[1])))
    return sorted(out)


def _links(state):
    return sorted(
        (k, v.get("source"), v.get("destination")) for k, v in state.get("modulations", {}).items()
    )


def binding(key, prior, actual):
    match = _links(prior) == _links(actual)
    info = dict(scope="fixed_vital_parameters", verified=match, modulation_targets_match=match)
    if prior.get("version") != "1.5.5" or actual.get("version") != "1.5.5":
        return info
    slot, macro = SLOT_KEYS.get(key), MACRO_KEYS.get(key)
    if slot or macro:
        old = _edges(prior, slot, macro)
        now = _edges(actual, slot, macro)
        info.update(scope="vital_matrix_slot" if slot else "vital_macro", verified=old == now)
        if slot:
            info["slot"] = slot
        if macro:
            info["macro"] = macro
        if old != now:
            info.update(reason="vital_automated_destination_changed", prior=old, now=now)
    elif key in FIXED:
        info["verified"] = True
    return info


def power_matches(value, observed):
    """Binary32 serialisation through Vital's -10..10 modulation power controller.
    No broad tolerance. Compare the actual reported value against one prediction.
    """
    if type(value) not in (int, float) or type(observed) not in (int, float) or not -10 <= value <= 10:
        return False

    def f(v):
        return struct.unpack("<f", struct.pack("<f", v))[0]

    return f(f(f(f(f(value) + 10) / 20) * 20) - 10) == observed


def explain(differences):
    rows = []
    for change in differences:
        if re.fullmatch(r"/modulations/\d+/params/power", change.get("path", "")) and power_matches(
            change.get("expected"), change.get("actual")
        ):
            rows.append(dict(change, reason="vital_1_5_5_modulation_power_binary32"))
    if rows:
        keys = {q["path"] for q in rows}
        differences[:] = [q for q in differences if q.get("path") not in keys]
    return rows
