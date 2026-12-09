# SPDX-License-Identifier: AGPL-3.0-or-later
"""Makes the dashboard pictures in this folder from the made-up data of demo_server.py, so
no real system's data ends up in the docs.

    python docs/screenshots/make_screenshots.py

Needs Google Chrome or Microsoft Edge (run headless) and Pillow (pip install pillow). Each
picture is a 1280-pixel-wide page, cut from the top of one card to the bottom of another
(found by their titles), at twice the pixel density for sharp text."""
import os, shutil, subprocess, sys, tempfile, urllib.parse
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
PORT = 8080          # the usual one: the System tab quotes it
WIDTH, SCALE, MARGIN = 1280, 2, 20

# file, tab, colours, first card ("top" = with the header), last card
SHOTS = [
    ("overview.png",        "overview", "light", "top",                 "Power flow"),
    ("overview-dark.png",   "overview", "dark",  "top",                 "Power flow"),
    ("roof-map.png",        "overview", "light", "Panels",              "Panels"),
    ("history.png",         "history",  "light", "top",                 "Through the day"),
    ("history-energy.png",  "history",  "light", "Energy per",          "Month by month"),
    ("panels.png",          "panels",   "light", "top",                 "Panel health over time"),
    ("system.png",          "system",   "light", "top",                 "Away from home"),
]


def browser():
    for p in [os.environ.get("CHROME", ""), shutil.which("chrome") or "", shutil.which("google-chrome") or "",
              shutil.which("chromium") or "", shutil.which("msedge") or "",
              r"C:\Program Files\Google\Chrome\Application\chrome.exe",
              r"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe",
              "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"]:
        if p and os.path.exists(p): return p
    sys.exit("Chrome or Edge not found: set CHROME to its path")


def run(exe, profile, url, *extra, height=900):
    args = [exe, "--headless=new", "--disable-gpu", "--hide-scrollbars", "--no-first-run",
            f"--user-data-dir={profile}", f"--window-size={WIDTH},{height}", "--virtual-time-budget=9000", *extra, url]
    return subprocess.run(args, capture_output=True, encoding="utf-8", errors="replace", timeout=120)


def content_bottom(img):
    """the last pixel row that isn't plain page background (the colour of the bottom-left corner)"""
    bg = img.getpixel((2, img.height - 2))
    px = img.load()
    for y in range(img.height - 1, 0, -1):
        if any(max(abs(a - b) for a, b in zip(px[x, y], bg)) > 6 for x in range(0, img.width, 7)): return y
    return img.height


def main():
    exe = browser()
    server = subprocess.Popen([sys.executable, "-I", os.path.join(HERE, "demo_server.py"), str(PORT)], stdout=subprocess.PIPE, text=True)
    try:
        server.stdout.readline()                                   # "demo dashboard on ..."
        for name, tab, theme, first, last in SHOTS:
            url = f"http://localhost:{PORT}/?theme={theme}&crop={urllib.parse.quote(first + '|' + last)}#{tab}"
            with tempfile.TemporaryDirectory() as profile:
                if "CROP ok" not in run(exe, profile, url, "--dump-dom").stdout:
                    sys.exit(f"{name}: couldn't find the cards '{first}' and '{last}' on the {tab} tab")
                png = os.path.join(profile, "shot.png")
                run(exe, profile, url, f"--screenshot={png}", f"--force-device-scale-factor={SCALE}", height=3000)
                img = Image.open(png).convert("RGB")
                bottom = content_bottom(img)
                img.crop((0, 0, img.width, min(img.height, bottom + MARGIN * SCALE))).save(os.path.join(HERE, name), optimize=True)
            print(f"{name}: {tab} tab, {theme}, {img.height and bottom // SCALE + MARGIN} px tall")
    finally:
        server.terminate()


if __name__ == "__main__":
    main()
