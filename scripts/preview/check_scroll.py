"""Regression test for focus animations fighting a drag on the bottom card."""
from run import Display, build


def main():
    build()
    display = Display()
    for pressed in (1, 0):
        display.lib.preview_pointer(160, 148, pressed)
        for _ in range(12):
            display.step(16)

    # Move 20 px in two reports, holding still between reports.
    positions = []
    for y in (250, 240, 240, 230, 230, 230, 230, 230, 230):
        display.lib.preview_pointer(130, y, 1)
        display.step(16)
        positions.append(display.lib.preview_drag_offset())
    assert positions == sorted(positions), positions
    assert 18 <= positions[-1] <= 20, positions
    print("Bottom card drag:", positions)


if __name__ == "__main__":
    main()
