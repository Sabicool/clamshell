#!/usr/bin/env python3
"""Fetch the emoji images Clamshell draws cards' emoji with.

    python3 tools/fetch_emoji.py [collection.anki2]

The 3DS has no colour emoji font, so emoji in cards are drawn as small
Twemoji images (CC-BY 4.0, https://github.com/jdecked/twemoji) bundled in
3ds/romfs/emoji/. This fetches a set of common emoji, plus every emoji used
in a collection's notes and templates if one is given.
"""

import os
import re
import sqlite3
import sys
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "3ds", "romfs", "emoji")
BASE = "https://cdn.jsdelivr.net/gh/jdecked/twemoji@15.1.0/assets/72x72/"

COMMON = (
    "😀😃😄😁😆😅😂🤣😊😇🙂😉😍🥰😘😋😛😜🤪🤔🤨😐😑😶🙄😏😬😌😔😪😴😷🤒🤕🤢🤮🥵🥶😵🤯🥳😎🤓🧐😕😟🙁"
    "😮😯😲😳🥺😦😧😨😰😥😢😭😱😖😣😞😓😩😫😤😡😠🤬💀☠️💩👍👎👌✌️🤞👏🙌🙏💪👀👁️🧠🫀🫁🦷🦴👶🧒"
    "❤️🧡💛💚💙💜🖤🤍💔❣️💕💯✅❌❎⭕❗❓❕❔⚠️🚫⛔🔴🟠🟡🟢🔵🟣⚫⚪🟥🟧🟨🟩🟦🟪⬛⬜⭐🌟✨⚡🔥💧🌡️"
    "💊💉🩸🩺🩹🦠🧪🧬🔬🏥🚑⏰⏱️⌛📌📍📎📝📖📚🔑🔒🔓💡🔔🎯🏆🥇🥈🥉👑🏷️🚩🎉🍒🍎🍋🍼☕🦘🐨"
    "➡️⬅️⬆️⬇️↗️↘️↙️↖️↔️↕️🔄🔁➕➖➗✖️♂️♀️⚕️"
    "🇦🇺🇳🇿🇬🇧🇺🇸🇨🇦🇮🇪🇿🇦🇮🇳"
    # icons for Clamshell's ring of actions
    "⏸️💤↩️✏️🔍📖⭐📋⌨️⏫⏬🗒️"
)

_BASE = "[\U0001F000-\U0001FAFF\u2190-\u21FF\u2300-\u23FF\u2600-\u27BF\u2B00-\u2BFF\u2934\u2935\u3030\u303D]"
_ONE = _BASE + "\uFE0F?[\U0001F3FB-\U0001F3FF]?"
# a flag (two regional indicators), or one emoji with its variation selector,
# skin tone and any zero-width-joined parts
EMOJI = re.compile("[\U0001F1E6-\U0001F1FF]{2}|" + _ONE + "(?:\u200D" + _ONE + ")*")


def filename(seq):
    # Twemoji names files by code point, joined with "-", leaving out FE0F
    # except inside sequences that have a zero-width joiner.
    cps = [ord(c) for c in seq]
    if 0x200D not in cps:
        cps = [c for c in cps if c != 0xFE0F]
    return "-".join(f"{c:x}" for c in cps) + ".png"


def from_collection(path):
    db = sqlite3.connect(f"file:{path}?mode=ro", uri=True)
    db.create_collation("unicase", lambda a, b: (a.lower() > b.lower()) - (a.lower() < b.lower()))
    text = [f for (f,) in db.execute("select flds from notes")]
    text += [bytes(c).decode("utf8", "replace") for (c,) in db.execute("select config from templates")]
    text += [bytes(c).decode("utf8", "replace") for (c,) in db.execute("select config from notetypes")]
    found = set()
    for t in text:
        found.update(EMOJI.findall(t))
    return found


def main():
    wanted = set(EMOJI.findall(COMMON))
    if len(sys.argv) > 1:
        wanted |= from_collection(sys.argv[1])
    os.makedirs(OUT, exist_ok=True)
    got = missing = 0
    for seq in sorted(wanted):
        name = filename(seq)
        dest = os.path.join(OUT, name)
        if os.path.exists(dest):
            got += 1
            continue
        try:
            with urllib.request.urlopen(BASE + name, timeout=30) as r:
                data = r.read()
            with open(dest, "wb") as f:
                f.write(data)
            got += 1
        except Exception:
            missing += 1  # not an emoji Twemoji draws (e.g. a plain arrow): left as text
    print(f"{got} emoji in {OUT}, {missing} not available")


if __name__ == "__main__":
    main()
