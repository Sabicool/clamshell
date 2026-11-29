#!/usr/bin/env python3
"""Compare Clamshell's card rendering with a real browser's.

    tools/.venv/bin/python tools/renderdiff.py <collection> <media dir> <out dir> <card id>...

For each card, desktop Anki (the anki package) renders the answer, headless
Google Chrome draws it as AnkiMobile/AnkiDroid would (class "mobile", card
scripts running), and Clamshell's renderer draws the same card
(build/host/anki3ds-cli shot). The two go side by side in <out dir>/<id>.png:
browser on the left, Clamshell on the right. Chrome runs with a throwaway
profile; nothing touches the user's own.
"""

import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CHROME = "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"
CLI = os.path.join(ROOT, "build", "host", "anki3ds-cli")
WIDTH = 400       # the 3DS top screen
ZOOM = 0.75       # Clamshell's default text zoom, applied to the whole page in Chrome

PAGE = """<!doctype html>
<html class="mobile"><head><meta charset="utf-8">
<base href="file://{media}/">
<style>
html {{ background: #fff; }}
body {{ margin: 6px; overflow-wrap: break-word; }}
.card {{ font-family: sans-serif; font-size: 20px; text-align: center; color: black; background-color: white; }}
img {{ max-width: 100%; height: auto; }}
{css}
</style></head>
<body class="card card{ord}"><div id="qa">{html}</div></body></html>
"""


def main():
    if len(sys.argv) < 5:
        print(__doc__)
        sys.exit(2)
    col_path, media, out = sys.argv[1], os.path.abspath(sys.argv[2]), sys.argv[3]
    ids = [int(x) for x in sys.argv[4:]]
    os.makedirs(out, exist_ok=True)
    from anki.collection import Collection
    from PIL import Image

    with tempfile.TemporaryDirectory() as tmp:
        copy = os.path.join(tmp, "collection.anki2")
        shutil.copy(col_path, copy)
        ours_col = os.path.join(tmp, "ours.anki2")  # Anki keeps its copy locked
        shutil.copy(col_path, ours_col)
        col = Collection(copy)
        profile = os.path.join(tmp, "chrome")
        for cid in ids:
            card = col.get_card(cid)
            r = card.render_output()
            page = os.path.join(tmp, f"{cid}.html")
            with open(page, "w") as f:
                f.write(PAGE.format(media=media, zoom=ZOOM, css=r.css, ord=card.ord + 1, html=r.answer_text))
            chrome_png = os.path.join(tmp, f"{cid}-chrome.png")
            subprocess.run([CHROME, "--headless=new", f"--user-data-dir={profile}", "--hide-scrollbars",
                            "--allow-file-access-from-files", f"--window-size={int(WIDTH / ZOOM)},2000",
                            "--virtual-time-budget=2000", f"--screenshot={chrome_png}", "file://" + page],
                           capture_output=True, timeout=60)
            ours = os.path.join(tmp, f"{cid}-ours")
            env = dict(os.environ, ANKI3DS_JS="1")
            subprocess.run([CLI, "shot", ours_col, str(cid), ours, media, str(ZOOM)], env=env, capture_output=True,
                           timeout=60)
            a = Image.open(chrome_png).convert("RGB")
            a = a.resize((WIDTH, int(a.height * WIDTH / a.width)), Image.LANCZOS)  # Clamshell's text zoom
            b = Image.open(ours + "-a.png").convert("RGB")
            # trim Chrome's empty bottom so the two are comparable
            bbox = a.point(lambda v: 255 - v).getbbox()
            if bbox:
                a = a.crop((0, 0, a.width, min(a.height, bbox[3] + 10)))
            h = max(a.height, b.height)
            both = Image.new("RGB", (a.width + b.width + 8, h), (200, 0, 200))
            both.paste(a, (0, 0))
            both.paste(b, (a.width + 8, 0))
            both.save(os.path.join(out, f"{cid}.png"))
            print(f"{cid}: {os.path.join(out, f'{cid}.png')}")
        col.close()


if __name__ == "__main__":
    main()
