"""d55 (blind g11): parameter names are written long or short ('Frequency' vs 'Freq'). Both sides of a parameter
query or name match are put in one canonical spelling, word by word, before comparing."""
import re

ABBREVIATIONS = {
    "frequency": "freq", "frequencies": "freq", "resonance": "res", "volume": "vol", "envelope": "env",
    "envelopes": "env", "attack": "atk", "release": "rel", "decay": "dec", "sustain": "sus", "threshold": "thr",
}
_WORD = re.compile(r"[a-z]+", re.IGNORECASE)


def canonical(text: str) -> str:
    """Lower-case text with each long word replaced by its short form ('Filter Frequency' -> 'filter freq')."""
    return _WORD.sub(lambda m: ABBREVIATIONS.get(m.group(0).casefold(), m.group(0).casefold()), str(text or "").casefold())


def term_in(term: str, text: str) -> bool:
    """A query word occurs in a parameter's text, in either spelling ('frequency' finds 'Freq', 'atk' finds 'Attack')."""
    t, low = canonical(term).strip(), canonical(text)
    return bool(t) and (t in low or t in "".join(ch for ch in low if ch.isalnum()))
