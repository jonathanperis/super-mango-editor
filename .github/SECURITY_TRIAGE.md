# Native file-access security triage

The native game and editor are local desktop applications running with the invoking user's filesystem permissions. They intentionally open user-selected level/experiment files and support an explicit native profile path. They do not expose these operations as a network service or run them with elevated privileges.

The following CodeQL `cpp/path-injection` findings were reviewed against the native input boundaries. Restricting every selected file to the repository would remove supported Open, Save As, profile, and replay behavior rather than establish a missing privilege boundary.

| Alerts | Input and operation | Assessment |
| --- | --- | --- |
| #42 | `editor_main.c`: command-line level path passed to `editor_load_level` | Intentional local-user file selection; the loader rejects overlong paths before opening. |
| #61 | `editor_files.c`: path returned by the native Open dialog | Intentional file selection by the user. |
| #59, #60 | `editor_files.c`: native Save As destination | The user selects the destination; private editor paths are rejected, existing targets require confirmation, and checked replacement/create-only policies protect concurrent changes. |
| #56, #57, #58 | `game_profile.c`: native profile read, lock, and save paths | The path comes from the explicit `--profile` option or the OS per-user preference directory, not a profile document field. Saves compare the baseline and use cooperating-process locking. |
| #75 | `app_session.c`: experiment path passed to `game_experiment_load` | The local user provides `--experiment PATH`, together with an explicit level. |
| #76 | `game_experiment.c`: fingerprint of the already selected level | The loader fingerprints `gs->level_path` and compares its content hash. It does not open the experiment document's `level_path` string. |

These are false positives for path-injection privilege escalation under the current native application contract. Reassess them if a network interface, privileged execution mode, automatic untrusted path selection, or a new file-access boundary is introduced. Keep CodeQL enabled; no query-wide suppression is added.

The profile key copies use bounded copies after existing key validation, with tests at the 255-byte accepted and 256-byte rejected boundaries. Recovery timestamp formatting uses caller-owned `struct tm` storage through the platform's reentrant conversion API. These changes remove the unsafe primitives reported by alerts #62, #63, and #64 while preserving the existing file formats and UI behavior.

## Raylib migration findings (PR #304)

Replacing opaque backend preference-path helpers with project-owned code makes
the existing local-user path flows visible to CodeQL. The following findings
were reviewed against the same desktop permission boundary:

| Alerts | Input and operation | Assessment |
| --- | --- | --- |
| #83 | `app_session.c`: explicit experiment path | Same user-selected replay contract as #75; experiment content does not select another file to open. |
| #84, #85 | `editor_main.c`: command-line level, normal or smoke mode | Intentional file selection; both routes reject overlong paths before opening. Smoke does not discover personal recovery/recent data. |
| #86–#93 | `editor_files.c`: playtest, recent files, autosave and recovery below the preference root | The invoking user's `HOME`/`XDG_DATA_HOME` determines the private root. Fixed application suffixes and generated filenames select these files; level documents cannot redirect that root. |
| #94–#102 | `editor_files.c`: selected-document fingerprints and saves | The document path originates from local selection. Existing baseline checks, create-only saves and explicit replacement decisions retain concurrent-write protection. |

These 20 path-injection findings were dismissed as false positives after explicit
maintainer authorization and saved-state verification. No query or check is disabled.

Alert #103 identifies the playtest path copy. Its preceding length check already
rejects insufficient capacity; the copy now also takes the explicit destination
capacity through `str_copy`, preserving failure-before-save and full-path copying.
Alert #104 prompted documentation of the debug overlay's collision/interaction
coordinate conventions. The learning/readability follow-up addresses #81 with
one early return per supported legacy binding range. A differential check retains
the same accepted IDs, rejected holes and integer extremes.

Alert #82 compares zoom values selected from the exactly representable set
`{1, 2, 3, 5}`, not accumulated floating-point estimates. It was dismissed as a
false positive after separate explicit maintainer authorization.
Initialization, toolbar selection and wheel input are the only production zoom
assignments. Their review threads were resolved after this contract check.

After token-preserving formatting, CodeQL reissued the zoom finding as `#105`
and the previously reviewed command-line editor path (`#85`) as `#106`.
Both replacement IDs were separately authorized for dismissal with the same
verified rationale. The PR alert readback reports no open scanning alerts.

## Audit remediation findings (PR #306)

The audit remediation moved and added local file operations, and the C/C++
analysis reissued the same path-injection class at new locations. Each was
reviewed against the desktop permission boundary above:

| Alerts | Input and operation | Assessment |
| --- | --- | --- |
| #130 | `editor_files.c`: `editor_load_level` reads the symlink-resolved target of the user-selected document | Same intentional selection as #61/#84. Resolving once and reading that exact file is what lets plain Save refuse a link repointed after load. |
| #127, #128, #129 | `editor_files.c`: plain Save fingerprints and replaces/creates the document's write target | Same as #94–#102. The target is the opened document, or the file behind its link only while the link still names the file this session read; Save As refuses symlinked destinations; private editor paths are rejected on the path actually written. |
| #126 | `editor_files.c`: recovery snapshot below the preference root | Same as #86–#93: `HOME`/`XDG_DATA_HOME` select the private root, fixed suffixes and generated names select the file. |
| #125 | `editor_files.c`: atomic recent-files temp file beside the recent list | Same preference root as #126; the temp name is the list path plus a pid suffix, created exclusively and renamed over the list. |
| #131 | `serializer_io.c`: `open()` of the parent directory to fsync it after a save | Opens (read-only) only the directory of a file the same save just wrote; it adds no new path source. |

Alert #122 is the zoom-preset equality check reissued after the editor event
code moved; it is the same exactly-representable `{1, 2, 3, 5}` comparison as
#82/#105. The two `cpp/poorly-documented-function` warnings (#123, #124) were
fixed by documenting `editor_clamp_placement` and `editor_entity_array`.

These eight findings (#122, #125–#131) were dismissed as false positives
after explicit maintainer authorization on 2026-10-06, as in the earlier
rounds. No query or check is disabled.

## Editor recovery split (PR #318)

Moving autosave and crash recovery out of `editor_files.c` into
`editor_recovery.c` reissued the path-injection class at the moved lines. No
path source or file operation changed; the code is the same as the reviewed
#86–#93 and #126:

| Alerts | Input and operation | Assessment |
| --- | --- | --- |
| #150 | `editor_recovery.c`: temp file for a recovery entry's metadata, beside that metadata | Same as #125/#126: `HOME`/`XDG_DATA_HOME` select the private preference root; fixed suffixes and generated ids select the file, and the temp is created exclusively. |
| #149 | `editor_recovery.c`: reading a recovery entry's metadata | Same as #86–#93: the metadata path is built from the private root and a generated id, not from level data. |
| #148 | `editor_recovery.c`: writing the autosave snapshot | Same as #126: the snapshot path is below the private root with a generated name. |
| #147 | `editor_recovery.c`: loading a recovery snapshot the user chose to restore | Same as #86–#93: the snapshot path comes from validated metadata below the private root. |

These four findings (#147–#150) were dismissed as false positives after
explicit maintainer authorization on 2026-10-07. No query or check is disabled.

## Create-only fallback without hard links (PR #315)

The editor fix that lets a create-only save work on drives without hard
links (FAT/exFAT, some network shares) added `open()` calls inside
`serializer_create_without_link`. The game profile's first save goes through
that create-only path, so the analysis followed the profile path into it:

| Alerts | Input and operation | Assessment |
| --- | --- | --- |
| #145, #146 | `game_profile.c`: first save of the player profile, temp file and target, through the create-only fallback | Same as #56–#58: the profile path comes from the explicit native `--profile` flag or the invoking user's per-user preference root (`src/shared/platform.c`: the Windows application-data folder from `SHGetFolderPathW`, `~/Library/Application Support` on macOS, `XDG_DATA_HOME` or `~/.local/share` elsewhere), never from profile file contents. The fallback claims the target with `O_EXCL` and writes through that descriptor, so it never replaces an existing file. |

These two findings (#145, #146) were dismissed as false positives after
explicit maintainer authorization on 2026-10-07. No query or check is disabled.

## Replay folder flag (PR #323)

`--replay-dir` lets scripted smoke keep its replay scripts under the build's
`OUTDIR` instead of the fixed `out/replays-smoke/`:

| Alerts | Input and operation | Assessment |
| --- | --- | --- |
| #152 | `game_replay.c`: `fopen(..., "r")` of `<--replay-dir>/<name>.replay` | Same class as #75 (`--experiment`) and #56–#58 (`--profile`): a local command-line path under the invoking user's permissions. It is length-checked, accepted only together with `--replay-script`, opened read-only, and the file name is still chosen from the fixed allow-list of script names, never from the flag. |

This finding (#152) was dismissed as a false positive after explicit
maintainer authorization on 2026-10-08. No query or check is disabled.

## Audit stack (PRs #326–#334)

The October audit stack moved file operations behind new helpers
(`serializer_install_temp`, `editor_read_stable_level`), split `GameState`
(`gs->world.level_path`), and added three features that touch files: ghost
runs stored beside the profile, the editor's Campaign view, and the resume
slot in the profile. The C/C++ analysis reissued the path-injection class at
the moved lines and reported it at the new ones. Each was read against the
desktop permission boundary above:

| Alerts | Input and operation | Assessment |
| --- | --- | --- |
| #177 | `editor_files.c`: `editor_load_level` reads the symlink-resolved target of the document named on the command line | Same as #130/#84: intentional selection by the local user; resolving once and reading that exact file is what lets plain Save refuse a link repointed after load. |
| #175, #176 | `editor_files.c`: plain Save creates or replaces the opened document's write target | Same as #127–#129: the target is the opened document; the replace is checked against the fingerprint taken at load, and the create-only policy is used when the file did not exist. |
| #173, #174 | `editor_files.c`: Save As fingerprints and writes the destination returned by the native dialog | Same as #59/#60 and #94–#102: the user picks the destination; private editor paths are refused, an existing target needs confirmation and is replaced only if unchanged since the fingerprint. |
| #172 | `editor_files.c`: the private playtest snapshot | Same as #86–#93: `HOME`/`XDG_DATA_HOME` select the per-user root and a fixed suffix selects the file; the old `levels/_playtest.toml` location is refused. |
| #171 | `editor_main.c`: `--smoke-test` loads the level named on the command line | Same as #84/#85/#106: intentional selection; overlong paths are rejected before opening, and smoke reads no recovery or recent-file data. |
| #170 | `editor_campaign.c`: Campaign view "Add" checks that `levels/<name>` exists | New. Only the file-name part of the picked path is used, joined to the fixed `levels/` prefix and accepted by `campaign_entry_path_valid` (no separators, no device names) before the existence check. The pick is accepted only when it is that very file. The check opens that `levels/` file read-only and closes it at once (`serializer_file_exists_utf8`); nothing is read from it or written here. |
| #168, #169 | `game_profile.c`: the profile save installs its temp file over the profile through `serializer_install_temp` | Same as #56–#58 and #145/#146: the path is the explicit `--profile` option or the per-user preference root, never a field of the profile document. The helper is the shared replace step that keeps the temp file when a Windows replace stops halfway. |
| #167 | `game_experiment.c`: fingerprint of the level already loaded | Same as #76: it fingerprints `gs->world.level_path` and compares the content hash; the experiment document's own `level_path` string is never opened. |
| #164, #165, #166 | `game_ghost_file.c`: reading and saving a level's ghost file | New. `game_ghost_file_path` builds the name from the profile's path (as in #56–#58) plus `-ghost-<level>.toml`, where `<level>` comes from a key `game_profile_key_valid` accepted: `levels/NAME.toml` with no path separator, control character or Windows device name. The file therefore stays beside the profile. Reads are size-capped and validated; saves go through an exclusively created temp file and the same install step, under the profile's lock. |

These 14 findings (#164–#177) were dismissed as false positives after
explicit maintainer authorization on 2026-10-10, as in the earlier rounds. No
query or check is disabled.

The same analysis raised eleven lower-severity findings, which were fixed in
code instead: nine float equality notes (#154–#162) now go through
`float_same_value` in `src/shared/geometry.h`, which compares stored values
bit for bit; the over-long Next Level case (#163) became
`session_open_next_level`; and the always-false coin-limit comparison (#153)
is compiled only when `MAX_COINS` is below the 64 bits of the coin mask.

After the stack landed, the analysis of `main` itself reported two more
findings of the same class that the pull-request runs had not shown:

| Alerts | Input and operation | Assessment |
| --- | --- | --- |
| #180 | `editor_recovery.c`: writing the autosave snapshot | Same as #148 and #126: the snapshot path is below the private preference root that `HOME`/`XDG_DATA_HOME` select, with a generated name; level documents cannot redirect it. |
| #181 | `main.c`: does the `--level` path typed on the command line exist in the folder the game was started from | New. Same class as #75/#152: a local command-line path under the invoking user's permissions. The check decides whether the typed path means a file in the launch folder or a bundled level. It tests that the path names a readable file by opening it read-only and closing it at once (`serializer_file_exists_utf8`); when it does, the path is kept as typed and the level loader later opens and reads it through the reviewed #84/#177 route. |

These two findings (#180, #181) were dismissed as false positives after
explicit maintainer authorization on 2026-10-10. The same run's two notes were
fixed in code: the float field's limit step moved out of an over-long switch
case into `limit_float_edit` (#179), and the ignored `fchown` result is kept
in a named variable instead of an empty `if` (#178).

## Mangolib move and its revert (PR #343)

PR #343 moved `src/shared/serializer_io.c` to `src/mangolib/mfile.c` with only
its header comment and own `#include` changed; the analysis of `main` then
reported #131 again at the new path, at the same line and columns and with the
same message:

| Alerts | Input and operation | Assessment |
| --- | --- | --- |
| #183 | `mfile.c`: opening the parent directory of a saved file to `fsync` it after the atomic rename | Same as #131. The directory is that of the file being saved: a level the editor saves (a path the user opened or chose), the campaign manifest the editor saves and the level files it lists, or the profile and ghost files below the private preference root that `HOME`/`XDG_DATA_HOME` select (or an explicit `--profile` path). All are the invoking user's own local paths under their own permissions; the directory is opened read-only and only synced. |

This finding (#183) was dismissed as a false positive after explicit maintainer
authorization on 2026-10-16. The restructure was then reverted, so the code is
back in `src/shared/serializer_io.c`, where #131 covers it.

## Editor settings file (PR #355)

The editor's Contrast toggle is now remembered in `editor_settings.txt`, read at
start-up and saved with the same exclusive-temp-then-rename write as the recent
list:

| Alerts | Input and operation | Assessment |
| --- | --- | --- |
| #188 | `editor_files.c`: reading `editor_settings.txt` | Same as #86–#93: the invoking user's `HOME`/`XDG_DATA_HOME` select the private preference root, and the fixed name `editor_settings.txt` selects the file; level documents cannot redirect it. Unknown keys and bad values are ignored. |
| #187 | `editor_files.c`: the temp file for saving `editor_settings.txt` | Same as #125: the temp name is the settings path plus a pid suffix beside it, created exclusively and renamed over the settings file. |

These two findings (#187, #188) were dismissed as false positives after explicit
maintainer authorization on 2026-10-16.

## Audit round 3 (PR #473)

Round 3 moved the editor's save and reload code and added an orphan sweep to
the recovery folder, so the C/C++ analysis reissued the path-injection class at
the new lines. No new way for a path to reach these calls was added:

| Alerts | Input and operation | Assessment |
| --- | --- | --- |
| #201 | `editor_files.c`: `editor_refresh_saved_level` reloads the document after a save (`level_load_toml_file`) | Same as #82/#105: the path is the document the invoking user opened (command line, file picker or recent list) and just saved; it is resolved with `serializer_resolve_save_target`, the same target the save wrote. The read is size-limited (`LEVEL_TEXT_MAX`) and parsed into a staging copy. |
| #199, #200 | `editor_files.c`: saving a recovered copy back to its original file when that file is gone (`level_save_toml_with_policy` with create-only, then `editor_finalize_save`) | Same as the Save path in #82/#105: the destination is the document's own path, which the user confirmed in the "Save Recovered Copy" prompt. Create-only refuses to replace anything that appeared there meanwhile. |
| #202 | `editor_recovery.c`: the orphan sweep reads a snapshot's first line (`level_read_recovery_path`) to rebuild a lost `.meta` | Same as #86–#93: `HOME`/`XDG_DATA_HOME` of the invoking user select the private preference root, and the file name is built from a 16-hex-digit id (`editor_recovery_<id>.toml`), so neither a level nor a recovery file can redirect it. Only the first line is read, and the destination it names is not opened. |

These are false positives for path-injection privilege escalation under the
native application contract described at the top of this file.

These four findings (#199–#202) were dismissed as false positives after explicit
maintainer authorization on 2026-11-11.

## Codebase audit fixes (PR #492)

Clearing truncated profile paths in `game_profile.c` and unifying
`editor_save_current_level_as_validated` onto `editor_finalize_save` in
`editor_files.c` moved two existing native file-access sites, so the C/C++
analysis reissued the same path-injection class with no new path sources:

| Alerts | Input and operation | Assessment |
| --- | --- | --- |
| #209 | `game_profile.c`: `read_native(profile->path, ...)` in `game_profile_open` | Same as #56–#58: the path comes from the explicit native `--profile` flag or the invoking user's per-user preference root (`src/shared/platform.c`), never from a profile document field. |
| #210 | `editor_files.c`: `editor_save_current_level_as_validated` calling `editor_finalize_save` (`serializer_fingerprint_utf8`) | Same as #59–#60, #94–#102, #173–#174, and #199–#200: fingerprints the local Save As destination the invoking user chose after the save write completes. |

These two findings (#209, #210) were dismissed as false positives after explicit
maintainer authorization on 2026-12-07. No query or check is disabled.
