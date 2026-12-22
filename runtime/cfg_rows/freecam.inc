// cinematic: the XCX Cinematic Toolkit (cinematic/HOOKS.md)
// Freecam (cinematic/runtime/freecam.c): the cinematic camera and its sequencer. Rows: runtime/cfg_rows/README.md.
CFG_ROW("FREECAM", "freecam", "1", "0|1", LIVE)                // 1: F3 turns the freecam on and off
CFG_ROW("FREECAM_SPEED", "freecam", "8", "0.1..500", LIVE)     // base flight speed, game units per second
CFG_ROW("FREECAM_SENS", "freecam", "1", "0.1..5", LIVE)        // mouse look sensitivity
CFG_ROW("FREECAM_HIDE_HUD", "freecam", "1", "0|1", LIVE)       // 1: the game's HUD hides while the freecam flies
CFG_ROW("FREECAM_HIDE_UI_PLAY", "freecam", "1", "0|1", LIVE)   // 1: the panels hide while a sequence plays
CFG_ROW("FREECAM_DOCK", "freecam", "1", "0|1", LIVE)   // 1: with the panels shown, the game picture moves to the top-left
CFG_ROW("FREECAM_UI_SCALE", "freecam", "1", "0.2..2", LIVE)   // the panels' text and sizes, times the window's
CFG_ROW("FREECAM_GHOSTS", "freecam", "1", "0|1", LIVE)   // 1: with the panels shown, the sequence's path and camera ghosts
CFG_ROW("FREECAM_GHOSTS_OTHERS", "freecam", "1", "0|1", LIVE)   // 1: with them, the other shots' paths, dimmed
CFG_ROW("FREECAM_MARKER_INTERVAL", "freecam", "0.5", "0.1..5", LIVE)   // seconds between the path's camera markers (0.1 to 5)
CFG_ROW("FREECAM_CAPTURE_DIR", "freecam", "", NULL, LIVE)   // smooth capture's folder; unset: captures beside the exe
CFG_ROW("FREECAM_CAPTURE_PNG", "freecam", "1", "0|1", LIVE)   // 1: smooth capture saves each frame as a PNG
CFG_KEY("FREECAM_UI_CHECK")      // freecam_ui.cpp: 1 logs panel items that stick out of their window
CFG_KEY("FREECAM_PROBE")   // freecam_probe.c: 1 logs the scene camera, logs the set-look-at calls and scans memory for the camera on F9 (RE aid)
