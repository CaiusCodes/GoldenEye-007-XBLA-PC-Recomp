# Stability audit, December 2026

Audited code: the version after v0.9.11 (commit `d716a57`), with the fixes below on top.
Everything here ran on one Windows 11 PC (Ryzen 7 7700X, RTX 4070 Ti, 3440 x 1440 screen) and one Steam Deck OLED.
"Copies" are separate copies of the game on one machine, joined over System Link on loopback addresses.

Statuses: *Confirmed and fixed*, *Confirmed and unresolved*, *Suspected*, *Reviewed only*,
*Tested successfully*, *Blocked by hardware or unavailable infrastructure*.

## Defects

| ID | Severity | Area | Evidence | Root cause | Fix | Verification |
|---|---|---|---|---|---|---|
| W1 | High | Co-op | *Confirmed and fixed.* A player who came back from death with START could not turn or aim any more. Train's script failed each time on it; v0.9.11 is not affected | The watch in co-op (new since v0.9.11) also takes START. Raised while the hands are being set up again, its request for the left hand is dropped and it waits for ever | `src/ge_coop.cpp`: START is not the watch's for half a second after a death; a watch that waits over 2 seconds asks again or is put away | `tools/coop-test/respawn_watch.py`, on Windows and the Steam Deck, host and guest. Train plays to its end again |
| L2 | High | System Link | *Confirmed and fixed.* A stray UDP packet on port 1000 (another program, a scanner) could crash a match | The original game trusts every packet that reaches its port | `src/ge_lan_packets.cpp`: packets are checked against the sizes and types the game sends | About 61,000 junk packets in a running match, no crash; `tests/lan_packets_test` |
| L3 | Medium | System Link | *Confirmed and fixed.* A match never ended once its host had left: 6 of 6 tries | The hand-over to the new host copies 4 of the 64 object states | `src/ge_host_change.cpp` hands over all 64 | The match ends, the lobby comes back and a rematch starts, 2 of 2 |
| S1 | Medium | Graphics | *Confirmed and fixed.* A damaged file in the shader cache crashed every start, or left the picture blank for good. A damaged pipeline list crashed the Vulkan driver at one level each time | Both were read without any check | `src/ge_shader_file.h`, `ge_native_shaders.cpp`, `ge_native_gpu.cpp`: checksums; a damaged shader is translated again, damaged list entries are dropped | Files cut, emptied, overwritten and with flipped bytes, Direct3D 12 and Vulkan: all start and draw Dam. `tests/shader_file_test`. Files from older versions have no checksum: flipped bytes in one are found by Direct3D 12 only, and repaired at the next start |
| P1 | Medium | Setup | *Confirmed and fixed.* A game package with a damaged file was accepted without a word | The hashes in the package were not checked | `packaging/launcher/stfs.cpp` checks each block | Good package: 1,803 files, none refused. One damaged byte: refused with a clear message, nothing left behind. Windows and Linux; `tests/stfs_test` |
| A1 | Low | Setup | *Confirmed and fixed.* Files could land in the wrong folder when a package has deleted entries | Folder numbers were counted without the deleted entries | `packaging/launcher/stfs.cpp` | `tests/stfs_test` (also with AddressSanitizer) |
| L1 | Low | Start | *Confirmed and fixed.* Two copies started in the same moment shared their memory | The memory's name was made from the clock alone | `patches/rexglue.patch`: the process number is in it too | Side-by-side starts of 2 to 8 copies throughout the audit |
| G1 | Low | Graphics | *Confirmed and fixed.* The PP7s, DD44 and Magnum sat too low in another player's hand (reported by players) | The remastered models' grip is lower than the hand of the remastered bodies | `src/ge_held_guns.cpp` lifts these four models in a character's hand. Classic graphics and your own gun are untouched | Close-ups on four bodies, before and after, both graphics modes |
| U1 | Low | Updates | *Confirmed and fixed.* After Check for Updates the main folder held two programs, `GoldenEye 007.exe` and `GoldenEye 007.exe.update-old` (reported by a player). Reproduced with v0.9.11 | Windows deletes no running program, and the updater is the old launcher. The next start through the launcher removed it, but Play in the update window starts the game itself | `packaging/launcher/update.cpp` moves the old launcher into the updater's own folder; `src/ge_update_cleanup.h`: the game removes it, and what v0.9.11's updater leaves, when it starts | Real updates from v0.9.11 and between two new versions, with Play and with Close: one program, 37 settings, saves, game data and eight files a player might have put there unchanged. `tests/update_test`. Linux never left anything (checked) |
| L4 | - | System Link | *Tested successfully; no defect.* This report first said that a player who leaves a match stays in it as a standing figure. He does not: he falls dead, within 3 s after Quit and 12 to 15 s after his PC is gone. The first check had looked after 9 s | The original game waits before it gives a silent player up | None needed | Three copies, once with Quit and twice with a closed copy, followed for 15 to 40 s on both PCs that stay |
| N1 | Low | Settings | *Confirmed and fixed.* The launcher took a comment behind a setting (`fullscreen = true # ...`) for a part of the value, and removed it when it changed the setting. The Linux setup did the same | It read up to the end of the line | `packaging/launcher/config_line.h`, used by both | `tests/config_line_test`; the real launcher keeps the comment, v0.9.11 removes it |
| N2 | Low | Linux | *Confirmed and fixed.* `GoldenEye 007.sh --update` in a folder that cannot be written to said "already running" | The lock file cannot be made | `packaging/linux/GoldenEye 007.sh` says that the folder cannot be written to | On the Steam Deck: the right message in a read-only folder, and still "already running" while another update runs |
| N3 | Low | Setup | *Confirmed and fixed.* If the new saves folder could not be recorded (a full disk), an empty or cut pointer file could stay behind | It was written over the old one | `packaging/launcher/core.cpp` writes it beside the old one, then puts it in place | With writing blocked, the old folder stays in use and the next try works. A really full disk was not tried |
| V1 | - | Graphics | *Tested successfully; no defect.* Suspected: a freeze when the graphics driver is lost under Vulkan while the game waits for a frame | - | A watchdog on its own thread restarts the game; `gpu_native_test_remove` now tests Vulkan too | The game's thread held for good and the device marked as lost: the game started again by itself. A real driver reset was not forced |

## Tests that ran

| Area | Result |
|---|---|
| Co-op missions | *Tested successfully.* All 20 missions, two copies, played by script to their real endings on the build with the fixes, no crash. See the table below |
| Co-op network | *Tested successfully.* Delay, jitter and loss (100 ms / 40, 250 / 60 / 5 %, 50 / 0 / 3 %), a 5-second outage, 409 broken packets, host closing, restarts, a second match after leaving |
| Co-op versions | *Tested successfully.* v0.9.11 with this version, each as host. v0.9.9 is recognised as another version |
| 2, 3 and 4 players | *Tested successfully.* Four copies in Dam, all in the same places; deaths and returns seen by all |
| System Link | *Tested successfully.* Six players, three matches in a row, one player lost and replaced, scores the same on every copy; a full lobby refuses two more and gives a free place away again |
| Split screen | *Tested successfully.* Four players in one window, kills and returns |
| Frame rates | *Tested successfully.* 60, 120, 240 and Unlimited, Direct3D 12 and Vulkan: game speed right, memory flat |
| Pictures | *Tested successfully.* 4:3, 16:9, 21:9 and 32:9 windows, render scales 1 to 3, minimising, resizing, both graphics modes; about 100 changes of the picture settings in play: memory flat after the first round |
| Input and sound | *Tested successfully.* 150 random pause presses with Faster Pause, Hold to Crouch, 60 changes of the sound settings in play, no sound device |
| Settings | *Tested successfully.* Kept over a restart; 32 broken settings files; upgrade from v0.9.9 and v0.9.11 |
| Setup | *Tested successfully.* Missing, wrong and damaged packages, names with other alphabets, read-only folders, a setup stopped half-way |
| Direct3D 12 failing | *Tested successfully.* The game starts again with Vulkan |
| Steam Deck | *Tested successfully.* Builds, its tests pass, setup, two-copy co-op in Dam. See the note on Dam below |

Dam's data backup: guards' bullets damage the two mainframes, 250 each, and one breaks above 1,000, so a burst of five
can fail the objective before it is used. Measured in co-op with a Bond standing in front of them, twice as host and twice
as guest, 45 s each: one mainframe was lost in one of the four, and every bullet counted once, the same on both PCs. The
damage is the original game's own code, so nothing was changed. It failed that way once in five mission runs.

## Co-op missions

Played by script, host and guest on one PC, 00 Agent (Frigate on Agent). Many steps use test commands
(moving a player, giving an item, god mode), so this shows that objectives, scripts and endings work on both copies,
not that a mission was played by hand. The runs with one lost objective end as "left with objectives not complete",
as in solo.

| Mission | Reached its ending | Objectives |
|---|---|---|
| Dam, Facility, Runway, Surface 1, Bunker 2, Silo, Frigate, Statue, Streets, Depot, Train, Jungle, Control, Aztec, Egyptian | yes | all done |
| Cradle | yes, 4 of 4 | all done, after 1 to 3 falls each |
| Archives | yes, 2 of 2 | all done once; once Mishkin's part failed in the scripted fight |
| Bunker 1 | yes, 4 of 5 | all done twice; otherwise Boris fled to a hiding place, as in rounds before these fixes. The fifth run was stopped by a fault in the test script |
| Caverns | yes, 3 of 3 | four of five done. "Minimize scientist casualties" failed each time: the scripted Bonds shot three scientists. All five done in three of nine earlier rounds |
| Surface 2 | yes, 2 of 2 | all done once; once one objective was missed |

A first round, on the build before W1 was fixed, was wrongly counted as a success: no mission crashed, but about half
never reached their ending. The stuck watch is the likely cause; the same scripts end with the fix in. Cradle still did
not end then: the test's god mode kept a Bond who had fallen alive at the bottom for good. Without it he dies, comes
back and the mission ends.

## Not tested

*Blocked by hardware or unavailable infrastructure:*

- Co-op and System Link between separate PCs, over a cable, a switch or a virtual LAN
- Real controllers: unplugging, plugging in again, switching, several at once
- Real keyboard and mouse use, including changing the keys (a test would have to take over the PC)
- Real fullscreen on 1440p, 4K, ultrawide and high-refresh screens
- Surround speakers, and changing the sound device while playing
- AMD and Intel graphics cards on Windows, Windows 10, macOS
- Every mission played by hand, and the other difficulties

## Measurements

Dam solo, walking and turning, 60 frames a second, one copy running:

| Build | Frames a second | Frame spacing: spread / longest | Memory | Handles | Processor |
|---|---|---|---|---|---|
| Before the fixes, Direct3D 12 | 60.00 | 0.21 ms / 20.5 ms | 1,185 to 1,187 MB | 1,076 to 1,075 | 0.39 cores |
| With all fixes, Direct3D 12 | 60.00 | 0.14 ms / 18.4 ms | 1,183 to 1,185 MB | 1,076 to 1,071 | 0.34 cores |
| With all fixes, Vulkan | 59.98 | 0.11 ms / 18.2 ms | 1,396 to 1,398 MB | 1,420 to 1,422 | 0.40 cores |

One run of about a minute each, so small differences mean nothing; no slowdown and no growth.

Four-copy co-op on Dam, everyone moving and firing for about 10 minutes: 60 frames a second in all four, memory flat after the first minute and a half (1,244 to 1,254 MB), handles and network sockets flat, Bonds in the same places on every copy.

## How to repeat

- Unit tests: `cmake -S tests -B out/tests -G Ninja`, `cmake --build out/tests`, `ctest --test-dir out/tests`
- Co-op scripts: `tools/coop-test`, results of earlier runs in `QA-MATRIX.md` there
