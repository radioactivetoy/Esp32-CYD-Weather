"""PlatformIO extra script: compile the drawing code for speed.

The firmware is built for size (-Os, the platform default) to leave room in
the 1.9MB app slot. Only LVGL, TFT_eSPI and GuiController (which
sends every drawn strip to the screen) decide how fast the screen draws, so
those get -O2 on top; the last -O flag on the command line wins.
"""

Import("env")  # noqa: F821 - provided by PlatformIO

FAST_LIBS = {"lvgl", "TFT_eSPI", "GuiController"}

found = set()
for lib in env.GetLibBuilders():  # noqa: F821
    if lib.name in FAST_LIBS:
        lib.env.Append(CCFLAGS=["-O2"])
        found.add(lib.name)

# Without this a renamed library would quietly make the screen slower
if found != FAST_LIBS:
    raise SystemExit(f"optimize_drawing.py: not found: {FAST_LIBS - found}")
