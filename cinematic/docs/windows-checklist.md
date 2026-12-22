# Windows checklist

The toolkit is written for Windows and Linux but was first built and played on Linux only. This list is what to try
on Windows before calling it working there. Each line says what to do and what should happen. Note anything that
differs, with `game\logs\xcx.log` from that session.

Before you start: build and install as [building.md](building.md) says, with a backup of `profile`, and load a save
in the open world.

| # | Try | Expected |
|---|---|---|
| 1 | Press F3, fly with W A S D, Q and E | The camera leaves the player and flies; the player stays where they were. |
| 2 | Move the mouse | The camera looks around smoothly, at the same speed as on Linux for the same sensitivity. |
| 3 | Turn the mouse wheel a few notches each way | Flight speed goes up and down by a step per notch; a free-spinning or fine wheel changes it smoothly, not in jumps. |
| 4 | Press F4 | The panels appear and the cursor is free. Hovering a clip's edge in the timeline shows a resize arrow, a text field shows a text cursor, a button a hand. |
| 5 | With the panels shown, hold the right button over the picture and move the mouse | The camera looks around while the button is held; the cursor comes back where it was when released, also if it was released outside the window. |
| 6 | Double-click the sequence name field, type `Ünïcödé 日本`, press Enter | The name shows exactly what you typed. The camera did not fly while you typed W A S D. |
| 7 | Start editing a field, press Esc | The edit is cancelled and the settings menu does not open. Esc again, outside a field, opens the menu. |
| 8 | Hold W, press Alt+Tab to another window, release W there, come back | Nothing keeps flying or repeating; the panels' keys are not stuck. |
| 9 | Hold Ctrl and click a number field; hold Shift and click two keys in the timeline | Ctrl+click lets you type a value; Shift+click selects both keys. |
| 10 | Insert three keys (I) at different places, press Ctrl+S, then Ctrl+S again | Both saves say "Saved". The file is in `profile\freecam\`. |
| 11 | Repeat 10 with Windows' user folder or the game folder under a name with non-English letters | Both saves still work. |
| 12 | Press F4 twice, open the sequence list, load the sequence | The keys come back; playing it (Space) moves the camera along them. |
| 13 | Board a Skell, set the look-at target to Player | The camera follows the Skell; after you get out, it follows the character again. |
| 14 | With the freecam on, check the HUD | The minimap and prompts are gone; F3 off brings them back. |
| 15 | Set a 60-frame sequence and press Record | The panels hide, then the status line says 60 frames were captured; the capture folder holds `f000000.png` to `f000059.png`, without gaps. |
| 16 | Quit the game and start it again | It starts normally, the settings in `[freecam]` are kept, and the saved sequence loads. |
| 17 | With the freecam on, fly slowly with Alt+W, and press Alt+I | No warning sound, also while Alt+W repeats. |
| 18 | On a keyboard layout with AltGr (German, French, Polish), type `@ € { ł` into the sequence name | All four appear. |
| 19 | Hold the right button over the picture to look around, press Alt+Tab, release it in the other window, come back | The panels can be clicked again; the cursor is visible and free. |
| 20 | With the freecam never turned on, play for a few minutes | The game behaves exactly as XCX Recomp's own build. |
