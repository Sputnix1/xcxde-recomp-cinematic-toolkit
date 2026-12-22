"""The hook modules with a validate_patches, whose sites an instruction patch may not change, for the tools that make
patches.

gen.py calls each module's validate_patches itself and stops on a refused patch. Setup then builds the game without any
code cheat, so tools/cheats.py asks here first and leaves out only the cheat that would be refused.
"""
from types import SimpleNamespace

import avatar_hair
import dev_warp
import freecam  # cinematic: the toolkit's freecam hooks
import load_menu
import mod_menu
import mod_state
import native_ui
import regions
import render_lists
import romfs_mods
import session_test

# cinematic: the XCX Cinematic Toolkit (cinematic/HOOKS.md)
MODULES = (avatar_hair, load_menu, dev_warp, freecam, mod_menu, mod_state, native_ui, regions, render_lists, romfs_mods, session_test)
BUILD = mod_state.BUILD   # the one build the hooks are for


def refusal(offsets):
    """Why gen.py would refuse patches at these offsets of the 2.0.0 main, or None.

    mod_menu is asked always, although gen.py asks it only with --mod-menu-hook: Setup passes that flag for every
    2.0.0 build (installer/steps.py, tools/dev_build.py). avatar_hair is asked always too, although gen.py asks it only with
    --avatar-hair-hook: a cheat on one of its sites is then left out of every build, so it cannot turn into a refusal in
    the builds that carry the hooks.
    """
    table = SimpleNamespace(sites={'main': dict.fromkeys(offsets)})
    for hooks in MODULES:
        try:
            hooks.validate_patches(table)
        except ValueError as e:
            return str(e)
    return None
