"""Run the real LVGL UI with an in-memory library and a Windows display."""
import argparse
import ctypes
import os
import subprocess
import sys
import time
from datetime import datetime
from pathlib import Path

from PIL import Image, ImageDraw

from build import DLL, HERE, ROOT, SOURCES, SRC, build

SIZE = 360
SHOTS = ROOT / "preview"
LOCALES = ["zh-CN", "zh-TW", "en", "ja", "ko", "es", "it", "de", "fr", "ru"]
RELOAD = 42


def changes():
    return tuple((p, p.stat().st_mtime_ns) for p in
                 [*SOURCES, *sorted(SRC.glob("*.h")), *sorted(HERE.glob("*.py"))] if p.exists())


class Display:
    def __init__(self, output_dir=SHOTS):
        self.output_dir = Path(output_dir)
        fonts = [Path(os.getenv("PODCASTS_PREVIEW_FONT", "")),
                 ROOT / "app/build/windows-cross/deps/v273/usr/project/config/fonts/SourceHanSans-Regular.ttc",
                 ROOT / "firmware-v273/usr/project/config/fonts/SourceHanSans-Regular.ttc",
                 Path(os.environ["WINDIR"]) / "Fonts/segoeui.ttf"]
        font = next((p for p in fonts if p.is_file()), None)
        if font is not None:
            print("Font:", font, flush=True)
            os.environ["PODCASTS_PREVIEW_FONT"] = font.resolve().as_posix()
        gcc_dir = Path(os.environ.get("PREVIEW_CC", "C:/msys64/ucrt64/bin/gcc.exe")).parent
        self._dll_dir = os.add_dll_directory(str(gcc_dir)) if gcc_dir.is_dir() else None
        self.lib = ctypes.CDLL(str(DLL))
        self.lib.preview_step.restype = ctypes.c_void_p
        self.lib.preview_init()
        self.mask = Image.new("L", (SIZE, SIZE))
        ImageDraw.Draw(self.mask).ellipse((0, 0, SIZE - 1, SIZE - 1), fill=255)
        self.step(20)

    def step(self, elapsed):
        address = self.lib.preview_step(elapsed)
        if not address:
            return False
        buf = ctypes.string_at(address, SIZE * SIZE * 4)
        self.frame = Image.frombytes("RGB", (SIZE, SIZE), buf, "raw", "BGRX")
        self.frame.putalpha(self.mask)
        return True

    def save(self, name, suffix=".webp"):
        self.output_dir.mkdir(parents=True, exist_ok=True)
        path = self.output_dir / (name + suffix)
        self.frame.save(path, lossless=True)
        print(path, flush=True)
        return path


def screenshots(output_dir=SHOTS):
    display = Display(output_dir)

    def click(x, y):
        for pressed in (1, 0):
            display.lib.preview_pointer(x, y, pressed)
            for _ in range(10):
                display.step(20)

    def drag(x1, y1, x2, y2, steps=10):
        display.lib.preview_pointer(x1, y1, 1)
        for _ in range(4):
            display.step(20)
        for i in range(1, steps + 1):
            x = round(x1 + (x2 - x1) * i / steps)
            y = round(y1 + (y2 - y1) * i / steps)
            display.lib.preview_pointer(x, y, 1)
            for _ in range(2):
                display.step(20)
        display.lib.preview_pointer(x2, y2, 0)
        for _ in range(20):
            display.step(20)

    display.save("podcasts")
    # Swipe down from the top edge to open the settings drawer.
    drag(180, 12, 180, 230)
    display.save("settings")
    click(180, 132)
    display.save("language")
    click(12, 180)
    click(180, 190)
    display.save("keyboard-layouts")
    click(12, 180)
    click(180, 14)
    for _ in range(20):
        display.step(20)
    click(180, 148)
    display.save("episodes")
    click(156, 145)
    display.save("episode")
    for x, pressed in [(9, 1), (75, 1), (130, 0)]:
        display.lib.preview_pointer(x, 180, pressed)
        for _ in range(6):
            display.step(20)
    click(291, 75)
    display.save("filter")
    click(12, 180)
    click(12, 180)
    click(349, 180)
    display.save("updates")
    click(12, 180)
    click(12, 180)
    click(240, 93)
    display.save("downloads")
    click(270, 50)
    # Switch from the interface language layout to the English layout before typing Latin text.
    if os.environ.get("PODCASTS_PREVIEW_LANGUAGE", "en") != "en":
        click(44, 243)
    # Enter "tech" using the actual on-screen keyboard.
    for x, y in [(151, 115), (94, 115), (94, 194), (179, 155)]:
        click(x, y)
    display.lib.preview_query.restype = ctypes.c_char_p
    if display.lib.preview_query() != b"tech":
        raise RuntimeError("Check the demo keyboard coordinates before saving search previews.")
    display.save("search")
    click(180, 292)
    display.save("search-results")


def new_episode_screenshot(output_dir=SHOTS):
    display = Display(output_dir)
    display.save("podcasts-new")


def layout_screenshots(output_dir=SHOTS / "layouts"):
    display = Display(output_dir)
    for pressed in (1, 0):
        display.lib.preview_pointer(270, 50, pressed)
        for _ in range(10):
            display.step(20)
    for _ in range(5):
        display.step(20)
    display.save(os.environ.get("PODCASTS_PREVIEW_LANGUAGE", "en"))


def window(args):
    import tkinter as tk
    from PIL import ImageTk

    ctypes.windll.user32.SetProcessDPIAware()
    root = tk.Tk()
    root.title("Podcasts  /  LVGL")
    root.configure(bg="#10151c")
    root.resizable(False, False)
    display = Display()
    scale = min(args.scale, max(1, (root.winfo_screenheight() - 150) // SIZE))
    screen = tk.Label(root, bg="#10151c", borderwidth=0, highlightthickness=0)
    screen.pack(padx=16, pady=14)
    bar = tk.Frame(root, bg="#10151c")
    bar.pack(pady=(0, 14))

    def paint():
        frame = display.frame
        if scale != 1:
            frame = frame.resize((SIZE * scale,) * 2, Image.Resampling.NEAREST)
        screen.photo = ImageTk.PhotoImage(frame)
        screen.config(image=screen.photo)

    def zoom(value):
        nonlocal scale
        scale = value
        for n, button in enumerate(buttons, 1):
            button.config(fg="#54aeff" if n == value else "#cedae4")
        paint()

    def capture(event=None):
        path = display.save(datetime.now().strftime("%Y%m%d-%H%M%S-%f"), ".png")
        root.title("Saved  /  " + path.name)

    def control(text, command):
        button = tk.Button(bar, text=text, command=command, bg="#192a3f", fg="#cedae4",
                           activebackground="#223953", activeforeground="white",
                           relief="flat", padx=12, pady=5, font=("Segoe UI", 10))
        button.pack(side="left", padx=3)
        return button

    buttons = [control(f"{n}×", lambda n=n: zoom(n)) for n in range(1, 4)]
    control("PNG  ·  F12", capture)
    control("Folder", lambda: os.startfile(str(SHOTS)))
    SHOTS.mkdir(parents=True, exist_ok=True)
    zoom(scale)
    for n in range(1, 4):
        root.bind(str(n), lambda e, n=n: zoom(n))
    root.bind("<F12>", capture)
    root.bind("<Escape>", lambda e: root.destroy())
    down = False

    def pointer(event, pressed):
        nonlocal down
        x, y = event.x // scale, event.y // scale
        if not down and (x - 180)**2 + (y - 180)**2 > 180**2:
            return
        down = pressed
        display.lib.preview_pointer(max(0, min(359, x)), max(0, min(359, y)), int(pressed))

    def wheel(event):
        if not down:
            pointer(event, False)
            display.lib.preview_scroll(-int(event.delta * 0.6))

    screen.bind("<ButtonPress-1>", lambda e: pointer(e, True))
    screen.bind("<B1-Motion>", lambda e: pointer(e, down))
    screen.bind("<ButtonRelease-1>", lambda e: pointer(e, False))
    screen.bind("<MouseWheel>", wheel)
    last = time.monotonic()
    original = changes()
    result = 0

    def tick():
        nonlocal last
        now = time.monotonic()
        if display.step(min(200, round((now - last) * 1000))):
            paint()
        last = now
        if display.lib.preview_done():
            root.destroy()
        else:
            root.after(10, tick)

    def watch():
        nonlocal result
        if original != changes():
            result = RELOAD + scale
            root.destroy()
        else:
            root.after(400, watch)

    if not args.no_watch:
        root.after(400, watch)
    tick()
    root.mainloop()
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--scale", type=int, choices=[1, 2, 3], default=2)
    parser.add_argument("--screenshots", action="store_true")
    parser.add_argument("--screenshots-locale", metavar="LOCALE")
    parser.add_argument("--screenshots-new", action="store_true")
    parser.add_argument("--screenshots-layout", metavar="LOCALE")
    parser.add_argument("--output-dir")
    parser.add_argument("--no-watch", action="store_true")
    parser.add_argument("--window", action="store_true")
    args = parser.parse_args()
    os.chdir(ROOT)
    if args.window:
        return window(args)
    if args.screenshots_new:
        os.environ["PODCASTS_PREVIEW_NEW"] = "1"
        build()
        output = Path(args.output_dir) if args.output_dir else SHOTS
        new_episode_screenshot(output)
        return 0
    if args.screenshots_locale:
        os.environ["PODCASTS_PREVIEW_LANGUAGE"] = args.screenshots_locale
        build()
        output = Path(args.output_dir) if args.output_dir else SHOTS / "localization" / args.screenshots_locale
        screenshots(output)
        return 0
    if args.screenshots_layout:
        os.environ["PODCASTS_PREVIEW_LANGUAGE"] = args.screenshots_layout
        build()
        output = Path(args.output_dir) if args.output_dir else SHOTS / "layouts"
        layout_screenshots(output)
        return 0
    if args.screenshots:
        build()
        sdk_env = dict(os.environ)
        for locale in LOCALES:
            env = dict(sdk_env, PODCASTS_PREVIEW_LANGUAGE=locale)
            command = [sys.executable, "-B", __file__, "--screenshots-locale", locale,
                       "--output-dir", str(SHOTS / "localization" / locale)]
            subprocess.check_call(command, env=env)
            command = [sys.executable, "-B", __file__, "--screenshots-layout", locale,
                       "--output-dir", str(SHOTS / "layouts")]
            subprocess.check_call(command, env=env)
        # Refresh the English screenshots in the preview root as well.
        env = dict(sdk_env, PODCASTS_PREVIEW_LANGUAGE="en")
        subprocess.check_call([sys.executable, "-B", __file__, "--screenshots-locale", "en",
                               "--output-dir", str(SHOTS)], env=env)
        env = dict(sdk_env, PODCASTS_PREVIEW_NEW="1")
        subprocess.check_call([sys.executable, "-B", __file__, "--screenshots-new",
                               "--output-dir", str(SHOTS)], env=env)
        return 0
    while True:
        before = changes()
        try:
            subprocess.check_call([sys.executable, "-B", str(HERE / "build.py")])
        except subprocess.CalledProcessError:
            if args.no_watch:
                return 1
            print("Build failed. Waiting for edits (Ctrl+C to stop)...", flush=True)
            while before == changes():
                time.sleep(0.5)
            continue
        # A child process releases the loaded DLL before the next link on Windows.
        command = [sys.executable, "-B", __file__, "--window", "--scale", str(args.scale)]
        if args.no_watch:
            command.append("--no-watch")
        code = subprocess.call(command)
        if code - RELOAD not in (1, 2, 3):
            return code
        args.scale = code - RELOAD


if __name__ == "__main__":
    sys.exit(main())
