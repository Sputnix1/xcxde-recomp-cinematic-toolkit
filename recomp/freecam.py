# cinematic: the XCX Cinematic Toolkit (cinematic/HOOKS.md)
"""Verified XCX DE 2.0.0 sites for the freecam (cinematic/runtime/freecam.c, cinematic/docs/freecam-re.md).

Entry hooks on the pinned 2.0.0 main only; another build gets no hooks. Each hook reads one flag and returns while
the freecam (or its RE probe) is off.

- FRAME, main+0x1e287c: the game's frame update (once per frame, game thread; also hooked by recomp/dev_warp.py,
  whose call the generator emits first). Freeze, game speed and the cutscene check run here.
- CAMERA, main+0xa17c6c: a view's camera update (x0 = the view; its camera object is *(view + 0x90)). It derives the
  projection from the FOV at +0x1f8 and builds the view matrices (main+0x13ca2fc); the hook runs first, so the
  values it writes are the ones the frame renders with.
- LOOKAT, main+0xa18618: the camera controller's set-look-at (s0 = roll, x0 = the view, x1 = eye, x2 = target, each
  three floats). It stores the eye at camera +0x0, the target at +0x140 and the roll at +0xf8, derives pitch, yaw and
  distance, then runs CAMERA. Replacing its arguments moves the camera the game renders and culls with.
- HUD_A, HUD_B, main+0xa1f1a0 and main+0xa1f218: the UI root's render callbacks that record the layouts' draws. The
  hook runs them with those draws left out while the HUD is hidden, and then returns (cinematic/runtime/xcx_hud.c).
"""

BUILD = 'ec4ed46bbc4a9ebbe7ce0af7a4a8ebbc09e5724a'
SHA256 = '0a9dbf1f3816dd0fab0a08883d538c74d9b9fd7d939cb29aaf0947d71a201026'

FRAME = 0x1e287c
CAMERA = 0xa17c6c
LOOKAT = 0xa18618
HUD_A = 0xa1f1a0
HUD_B = 0xa1f218
HOOKS = {FRAME: 'rt_freecam_frame(c);', CAMERA: 'rt_freecam_camera(c);', LOOKAT: 'rt_freecam_lookat(c);',
         HUD_A: 'if (rt_xcx_hud_draw(c, 0x7000a1f1a0ull)) return;',
         HUD_B: 'if (rt_xcx_hud_draw(c, 0x7000a1f218ull)) return;'}
WORDS = {FRAME: 0x6dbd23e9, CAMERA: 0xfc1a0fee, LOOKAT: 0xd10103ff,
         HUD_A: 0xa9be7bfd, HUD_B: 0xa9be7bfd}


def verified(mod):
    """True for the pinned 2.0.0 main, False for any other module or build; a pinned build whose words differ is an error."""
    if mod.name != 'main' or mod.nso.build_id != BUILD:
        return False
    if mod.nso.source_sha256 != SHA256 or mod.base != 0x7000000000:
        raise ValueError('Freecam: build identity mismatch')
    for offset, word in WORDS.items():
        if mod.word(mod.base + offset) != word:
            raise ValueError(f'Freecam: instruction mismatch at main+{offset:#x}')
    return True


def entry(mod, address):
    return HOOKS.get(address - mod.base, '')


def validate_patches(table):
    """An instruction patch on a hooked function's first instruction would replace what the hook sits in front of."""
    for off in table.sites.get('main', {}):
        if off in HOOKS:
            raise ValueError(f'Freecam: patch at the hooked entry main+{off:#x}')
