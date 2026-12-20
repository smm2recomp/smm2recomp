# #157: v0.8.0 asked for the game files again after an update (resume note)

Branch fix/157-keep-dump-path (worktree worktrees/path-157, from origin/main 1714588d). Not merged, not pushed.

## Cause
- Nothing in setup / paths changed between v0.7.24 and v0.8.0 (git diff: paths.c, main.c, gamebuild.c, launcher.mm's
  setup logic untouched). The data folder per platform is the same.
- v0.8.0 is the first release since v0.6.0 whose GAMELIB_ID changed: 4649b17c (#156 overlapping pipes) added hook
  points to games/smm2/mods/smm1_extras.py, a GAMELIB_SRCS input (v0.8.1 changes it again: native_view.py,
  patches.py). Checked tag by tag: v0.6.0..v0.7.24 never changed the id's inputs.
- So the old smm2game library's .id no longer matched: gamelib_present() false -> launcher_needed() true -> the setup
  screen, for the first time after an update for these players.
- The setup screen only let you start when every source in launcher.ini (game=) passed check_game_source, and needed
  at least one. It never looked at the files already set up in <data>/extracted. A player whose launcher.ini sources
  were gone (moved/deleted folder, a launcher.ini left in the old unpacked program folder on Windows, where the data
  folder is the program folder) or never there (exefs/romfs put in extracted/ by hand) got "Choose your game files (1)"
  / "One of the game files can't be used (1)" with Play disabled, although the files were all there. Rolling back to
  v0.7.24 worked because its id matched the old library. Re-pointing at the folders = sources ok -> rebuild -> works.
- Platforms: desktop (Windows, Linux, macOS). iOS links the game code in (gamelib_present always true), Android too.

## Fix
- runtime/setup_rules.h (new, pure): setup_games_ready() - the files already set up (game_files_ok on extracted/) are
  enough to start; setup_source_redoes_files() - a source the files weren't set up from re-runs setup.py only if it's
  usable (a gone one leaves the files as they are).
- runtime/ui/launcher.mm: can_start uses setup_games_ready (files_in_place via cached_check 'x'); job_thread uses
  setup_source_redoes_files and passes only usable sources to setup.py; card 1 says "Already set up..." and the footer
  "Your game files are already set up: this version builds its game code from them."
- Still a click on "Set up and play" (a long build isn't started unasked).
- Test: tools/test_setup_rules.c, make test-setup-rules, in scripts/check.sh.
- Not run in the real app (no game launch); logic + compile only.
