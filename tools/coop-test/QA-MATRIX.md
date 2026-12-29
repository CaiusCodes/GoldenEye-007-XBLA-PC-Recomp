# Online co-op QA matrix

Branch `online-coop`, QA and stabilisation pass of 2026-12-19 (evening). Co-op is off by default and not in any
release. Every result below was run on one Windows PC with up to four copies of the game talking over loopback
addresses (127.0.0.5 host, .6/.7/.8 guests) through the game's System Link plus the co-op channel (UDP 41007),
driven by the scripts in this folder. Nothing here was played by a person, and no real LAN, Wi-Fi or internet
link was used: the bad-network results come from the test-only impairment cvars (below), not real routers.

Results: **PASS**, **FAIL** (open bug), **PARTIAL** (works with a known gap), **NOT RUN** (could not be done
with this rig). "Tested" = measured in a running game; "reasoned" = read from the code, not measured.

## Fixed during this pass

| Bug (found by) | Fix | Commit | Retest |
|---|---|---|---|
| Guest crashed when the host removed a dead reinforcement/clone guard (clonekill.py; every run) | The host sent vehicles' models as if they were guards' (0x9C "animation" bytes past a 0x20-byte object model = the next models in the pool); guests wrote them over their own neighbouring models, zeroing a hat's model, whose removal then crashed | 65fb0f6 (+ build fix 2aa90d3) | PASS: 12 clone kills, both PCs alive, 0 bad-model warnings |
| Bonds 2/3 frozen at Control's start (sweep) | Start/respawn spots must have room (SpotFree): a level pad there is a guard's own spot | 15c110e, 585b4a4 | PASS: every Bond walks in all 20 missions |
| A dead guard's body stayed on a guest after a 5 s host outage (netcond) | Removals and guard events are resent for 20 s, not 3; late script texts dropped | f927f14 | PASS: 5/10/15 s host outages |
| Anyone who could reach the port could join as a player not in the match, or take over a guest's slot (fuzz.py) | HELLO only for a player in the match's player table, never one another address holds; all messages checked for sender and values | f927f14 | PASS: 368 bad packets, 4 joins refused, no crash |
| Host leaving left the guests in a mission whose guards never move again, with no way to finish (disc.py) | A guest silent-host for 20 s ends the mission itself: CONNECTION LOST / Host left, START to the lobby | f927f14 | PASS (3 players) |
| After the game moved the lobby to a new host, the next co-op mission still treated the departed PC as host: nobody ran the guards (disc.py) | Host read from the game's current session record, not the first one | f927f14 | PASS: next mission, 64 guards matched and moving on both |
| No sea in co-op Frigate, black below the horizon (j, 2026-12-20) | The skipped intro is where a mission sets the level's sky, fog and sea; co-op kept the title screen's, so every co-op level also had the wrong fog. Set up when the intro is skipped | 362a04c | PASS: Frigate sea on host and guest, water and fog records identical to solo; Dam, Jungle, Streets, Cradle use their own fog |
| 65fb0f6 and 585b4a4 did not compile on their own (hunks staged into the wrong place; the tested working tree was right) | Moved back | 2aa90d3 | builds |
| Every co-op Bond started, and respawned, with no weapons at all (inventory log, 2026-12-20) | The match's respawn handler misreads a solo setup's intro (no watch-record case) and gave nothing; the kit is now given as begin-life does | a654c23 | PASS: fists + PP7 with ammo on host and guest, at the start and after respawns (Runway, Dam) |
| Co-op Bonds never saw their own gun or hands (HUD and firing worked) | The solo body set-up locks both hand models until the solo intro ends, which a match never has; this PC's Bond is unlocked at its spawn | a654c23 | PASS: PP7 and hand drawn on both PCs; other Bond's body intact |
| Co-op Bonds could not see each other (found while checking the above) | Player-count site 820B4ECC (playerTick) told one player, which hides another Bond's body | eaefcde | PASS: each PC sees the other Bond walk, fire, get hit, die and respawn (Dam) |
| A lobby-started mission did not keep site 820BF514 real (the rig always passed it) | Forced real online | eaefcde | PASS: lobby-started Dam runs |

## 1. Campaign: the 20 missions

Four copies, each mission loaded twice in two 4-player sweeps (sweepn.py), end -> lobby -> next mission each time.
"Guards" = guard count, then guards on each guest with no host guard within 60 units, 10 s after the start.

| # | Mission | Difficulties loaded | Start spots (4 players) | Every Bond walks | Guards (count, unmatched per guest) | Objectives listed on every PC | Load + sync | Objectives completed in co-op |
|---|---|---|---|---|---|---|---|---|
| 1 | Dam | Secret Agent, 00 Agent | 4, min 80 apart | yes | 36, 0/0/0 | 4 | PASS | NOT RUN |
| 2 | Facility | Agent, Secret Agent | 4, min 70 | yes | 64, 0/0/0 | 5 | PASS | NOT RUN |
| 3 | Runway | Agent, 00 Agent | 4, min 71 | yes | 10, 0/0/0 | 4 | PASS | NOT RUN |
| 4 | Surface 1 | Agent, Secret Agent | 4, min 80 | yes | 9, 0/0/0 | 4 | PASS | NOT RUN |
| 5 | Bunker 1 | Secret Agent, 00 Agent | 4, min 70 | yes | 24, 0/0/0 | 5 | PASS | NOT RUN |
| 6 | Silo | Agent, 00 Agent | 4, min 34 | yes | 76, 0/0/0 | 5 | PASS | NOT RUN |
| 7 | Frigate | all three | 2 spots, pairs share | yes (all walk off) | 47, 0/0/0 | 4 | PARTIAL | NOT RUN |
| 8 | Surface 2 | Agent, Secret Agent | 4, min 80 | yes | 7, 1/1/1 (a guard still spawning) | 4 | PASS | NOT RUN |
| 9 | Bunker 2 | Secret Agent, 00 Agent | 4, min 80 | yes | 37, 0/0/0 | 5 | PASS | NOT RUN |
| 10 | Statue | Agent, Secret Agent | 4, min 80 | yes | 5, 0/0/0 | 5 | PASS | NOT RUN |
| 11 | Archives | Agent, 00 Agent | 4, min 71 | yes | 30, 0/0/0 | 4 | PASS | NOT RUN |
| 12 | Streets | Agent, Secret Agent | 4, min 80 | yes | 38, 0/0/0 | 3 | PASS | NOT RUN |
| 13 | Depot | Secret Agent, 00 Agent | 4, min 80 | yes | 14, 0/0/0 | 5 | PASS | NOT RUN |
| 14 | Train | Agent, Secret Agent | 4, min 80 | yes | 40, 0/0/0 | 5 | PASS | NOT RUN |
| 15 | Jungle | Agent, Secret Agent | 4, min 80 | yes | 42, 0/0/0 | 4 | PASS | NOT RUN |
| 16 | Control | Secret Agent, 00 Agent | 4, min 70 | yes (fixed) | 42, 0/0/0 | 3 | PASS | NOT RUN |
| 17 | Caverns | Secret Agent, 00 Agent | 4, min 80 | yes | 78, 0/0/0 | 5 | PASS | NOT RUN |
| 18 | Cradle | Agent, 00 Agent | 4, min 70 | yes | 6, 0/0/0 | 2 | PASS | NOT RUN |
| 19 | Aztec | Agent, 00 Agent | 4, min 70 | yes | 38, 0/0/0 | 2 | PASS | NOT RUN |
| 20 | Egyptian | Agent, 00 Agent | 4, min 80 | yes | 15, 0/0/0 | 2 | PASS | NOT RUN |

- Each difficulty was loaded in 13-14 of the missions and all three in Frigate; the difficulty and objective
  list matched on every PC every time (tested). Not every mission at every difficulty (NOT RUN: Dam Agent, etc.).
- **Objectives completed in co-op: NOT RUN for all 20.** Finishing a mission needs someone (or a bot) to play
  it; the rig can only walk, turn and shoot. What was tested: objective status kept in step (earlier session,
  Dam: host and guest both see an objective done/failed), the mission's end through the game's own end call on
  the host (ge_coop_test_end_level, complete and failed, every sweep change), MISSION COMPLETE and MISSION
  FAILED on every PC.
- Intros: played on every PC in step since 2026-12-20 (section 13). Endings: the solo debrief on every PC
  (section 12); ending cut-scenes NOT RUN.
- Retries/back to the lobby: 40 mission changes in the sweeps plus 9+ in the soak, no failures (tested).

## 2. Player counts

| Test | 2 players | 3 players | 4 players |
|---|---|---|---|
| All 20 missions load and sync | earlier sweeps | earlier sweeps | PASS (2 sweeps) |
| Network conditions | PASS (14 conditions) | PASS (7) | PASS (7) |
| Guest leaves mid-mission / on the end screen | | PASS / PASS | |
| Host leaves mid-mission, new host's next mission | | PASS | |
| Co-op rules (deaths, end) | PASS | | |
| Bad packets | PASS | | |
| Long soak (35 min) | | PASS (section 5) | |

## 3. Network conditions (Dam, guests shooting guards, host cloning guards)

Made with the test-only cvars `ge_coop_test_rtt_ms`, `_jitter_ms`, `_loss_pct`, `_outage_ms` (ge_coop_impair.cpp):
every copy holds or drops what it sends, co-op packets and the game's own System Link traffic alike. Each
condition ran 35 s. "After" = 4 s after the condition ended: guards on each PC, guards unmatched per guest
(> 60 units from the host's), the guest Bond's position as the host sees it vs its own.

| Condition | 2 players | 3 players | 4 players |
|---|---|---|---|
| 0 ms | PASS: 0 unmatched | PASS: 0 | PASS: 0 |
| 50 ms RTT | PASS: 0 | | |
| 100 ms RTT | PASS: 0 | PASS: 0 | PASS: 0 |
| 150 ms RTT | PASS: 0 | | |
| 250 ms RTT | PASS: 0 | PASS: 0 | PASS: 0 |
| 100 ms +/- 80 jitter | PASS: 0 | PASS: 1 of 25 still apart | PASS: 0 |
| 250 ms +/- 120 jitter | PASS: 0 | | |
| 50 ms, 1% loss | PASS: 0 | | |
| 50 ms, 3% loss | PASS: 0 | | |
| 50 ms, 5% loss | PASS: 0 | PASS: 0 | PASS: 2 of 18 still apart |
| 100 ms +/- 40, 3% loss | PASS: 0 | | |
| Guest outage 5 s | PASS: 0 | PASS: 0 | PASS: 0 |
| Guest outage 15 s | PASS: 0, guest Bond 13 units off | | |
| Host outage 5 s | PASS (after the resend fix): 0 | PASS: 0 | PASS: 0 |
| Host outage 10 s / 15 s | PASS: 0 / 1 of 37, Bonds 6-9 units off | | |

- No crash in any condition; guard counts identical on every PC after every condition (tested).
- During outages guests' guards stand still (they are the host's puppets) and catch up when packets return.
- "Still apart" guards were within one check of a death or a move; no condition left a lasting mismatch
  (the next condition's checks were clean).
- The game's own System Link layer marks a PC dead after ~20 s of silence; the co-op layer logs "nothing from
  player N for 5 s" and "heard again" (tested).
- Traffic: the host sends every guard every frame, ~570 packets/s and ~0.8 MB/s per guest on Dam (tested,
  log counters). Fine on a LAN; too much for many home internet uploads with 3 guests (reasoned).

## 4. Disconnects, host authority, bad data

| Case | Result |
|---|---|
| Guest's game ends mid-mission (3 players) | PASS: host and the other guest carry on, guards matched; the gone Bond counts as down (health 0) on both, so "everyone down" still works; the host stops sending to it after 30 s |
| Guest's game ends on the end screen (3 players) | PASS: the other two go to the lobby and play the next mission (Facility, 64 guards matched) |
| Host's game ends mid-mission (3 players) | PASS (fixed): guests show CONNECTION LOST / Host left after 20 s, START to the lobby, the game makes one guest host, the next co-op mission runs under it (guards matched and moving) |
| Guest outage then back (5/15 s) | PASS: carries on where it was, guards catch up within the 4 s check |
| Graceful quit through the pause menu | NOT RUN separately (same path as a closed game for the others, reasoned) |
| Bad packets (fuzz.py, 368): junk, wrong magic/version/stage, oversized counts, guard entries with addresses outside the game, hits from a PC that never joined, HELLO as player 200/3/1 from an outsider, spoofed host address on another port | PASS: none applied, counted as refused (host 27, guest 21), 4 joins refused, guards still matched, no crash |
| Duplicated events | PASS (by design, tested indirectly): hits, damage and events carry sequence numbers and are sent 3x / resent; receivers drop repeats (every run sends them repeatedly) |
| Host authority | Guard AI, spawns, vehicles, mission end and objective folding run on the host only; a guest's EndLevel is ignored (tested); guests' hits are requests the host applies (tested) |

## 5. Extended stability

**35-minute soak, 3 players** (longsoak.py): 8 missions in turn, 4.5 min each (Facility, Runway, Surface 1,
Bunker 1, Silo, Statue, Archives, Train), mission end -> lobby -> next each time; guests shot guards every few
seconds, the host cloned a guard at its Bond regularly, Bonds walked. Checked every 30 s and at each change.

| Measure | Result |
|---|---|
| Crashes / freezes | PASS: none; all three copies running at the end |
| Frame rate | PASS: 60.0 fps every minute on every copy, 0 frames over 25 ms, worst frame 22-24 ms |
| Memory (working set per copy) | 1181 MB at the start, +1-3 MB per mission change, one step of +68 MB on loading Silo that stayed (largest level), 1260 MB at the end. No steady climb seen within 35 min: PARTIAL (a longer run would show a slow leak below ~2 MB per mission) |
| Guards in step | PASS with a note: counts identical on every PC at every check; 1-3 guards of ~70 more than 60 units apart at single checks in Silo, and 1 of 7-21 for about 2 minutes in Runway. A 2.5-minute 2-player Runway rerun comparing each guard by address found 0 apart (not reproduced) |
| Traffic | host sent 451,690 packets in 4.5 min of Facility (64 guards) to 2 guests: ~840 packets/s per guest, about 1.3 MB/s per guest at 352 bytes per guard per frame (reasoned from the packet size); guests send ~6 packets/s |
| Restarts | 8 mission changes + the sweeps' 40: no failure |

Not run: 60 minutes, 4 players in the soak, CPU/GPU load per copy (all copies share one PC and GPU here).

## 6. Co-op rules (2 players, Dam, tested)

| Case | What happens |
|---|---|
| Guest dies | Down (red screen) until its player presses START: no auto-respawn within 16 s. Then back at a spot 100-600 units from the living mate with room around it. Host unaffected. |
| Host dies | Same as the guest; guards keep running (the host's game still runs them). |
| Both down | After 3 s the host ends the mission: MISSION FAILED on both PCs, START to the lobby. |
| Host finishes while the guest is dead | MISSION COMPLETE on both PCs (the dead guest too). |
| Progress/unlocks | Was: no save file changed on either PC after MISSION COMPLETE. Now recorded on every PC (section 12). |
| Guards attack guests | Guards shot the walking guest: 8 hits applied, health 1.00 -> 0.50 on both PCs (tested). Pursuit (guards following a guest) not measured separately. |

### Design questions

1. **Unlocks**: should a co-op completion count towards the solo save (mission unlocked, best time, cheats)? j 2026-12-20: yes, for everyone, with the solo debrief. Built (section 12).
2. **Respawns**: j (2026-12-20): adjustable, unlimited by default. Built: lobby row Respawns (Unlimited, None, 1, 2, 3, 5, 10), section 8.
3. **Inventory after respawn**: j: players keep mission items. Built: a respawned Bond gets the start kit plus the keys, gadgets and documents it carried; its death leaves them out of the drop.
4. **Pickups**: j: adjustable, shared by default. Built: lobby row Pickups (Shared, Separate). (Before this, the match itself already removed walked-over ammo/guns on the other PCs; keys and carried items were not shared.)
5. **Level-script events a guest triggers**: j: guests should trigger mission events. Built: the scripts' Bond checks count any living Bond; a guest's use of an object or a gadget reaches the other PCs.
6. **Intros** play on every PC together and the solo debrief follows the end (sections 12, 13; j 2026-12-20).
7. **Host leaving** ends the mission for everyone after 20 s (no host migration inside a mission).

## 8. Co-op rules (2026-12-20, two copies: host + guest)

Lobby rows on the host's settings page (row centres in menu units for `NET_LOBBY`: co-op on = Scenario 100,145 then 100,292; when on,
Mission 100,165, Difficulty 100,185, Respawns 100,205, Pickups 100,225). Without the lobby (rig `NET_STAGE`),
the test cvars `ge_coop_respawns` / `ge_coop_shared_pickups` set the same rules.

| Test | Result |
|---|---|
| Start kit (Runway, Dam) | PASS: fists + silenced PP7 + ammo for both Bonds on both PCs (invdump.py, captures) |
| Respawn limit 1 | PASS: death screen "press start (1 left)", respawn works, next death "no respawns left", START refused, Bond stays down |
| Unlimited respawns | PASS: repeated deaths and respawns, start kit each time |
| Shared pickups: guest walks over an ammo box | PASS: gone on the host as well (the match's own message); guest gets the grenades |
| Separate pickups: same box | PASS: still on the host after the guest took it; the host takes its own copy; both get the grenades |
| Shared key (Runway's key, type 4) taken by the guest | PASS: taken out of the host's level (share message) |
| Mission items kept: key (inventory prop), data thief, key analyser | PASS: carried again after death and respawn; nothing dropped |
| Guest in a level-script trigger room (Runway, pad 104 room) | PASS: the host's script saw it ("in the room with pad 104 by player 1") |
| Guest uses an object (switch use, propobjInteract) | PASS: host's copy gets the same activated mark (runtime 0x4000) and the use is worked there |
| Guest uses a gadget on an object | PASS: host's copy gets the same gadget-used mark (state 0x40) |
| Lobby rows | PASS: host set Respawns 1 and Pickups Separate; the guest's lobby shows them; both PCs started with those rules |
| A real switch-opened door or gadget-locked door end to end | NOT RUN (test cvars used the nearest object) |

## 9. Characters (j 2026-12-20: "Seeing 3 or 4 bonds can be rather confusing")

Every co-op Bond used to be the solo Bond in the mission's costume, with no gun in its hand. Now each looks like the character its player
picked on the lobby's player card (select your own name in the lobby, then Character); a player who picks Bond
wears the mission's costume. Cvar `ge_coop_lobby_characters` (Debug, on) turns it off. A drawn gun is now given to
the Bond's body to hold, as in a match (gun tick count sites 0x820AC2A8, 0x820ACD6C, 0x820AC020).

| Test | Result |
|---|---|
| Dam, 2 copies, lobby defaults (host Bond, guest Natalya) | PASS: host sees Natalya, guest sees Bond in the Dam fatigues; guns and hands drawn |
| Natalya dies and respawns | PASS: body on the floor, back standing after START; the character stays |
| Caverns (78 guards), 4 copies, defaults Bond/Natalya/Trevelyan/Xenia | PASS: all four seen as their characters on every PC, Bond in the Caverns costume, no crash |
| Guest picks Mayday on the player card | PASS: both PCs' tables get it in the lobby; the host sees Mayday in the mission |
| The other Bond holds its gun (j: "couldn't see the other players holding a gun") | PASS after the fix below: Dam, Natalya with her PP7 and Bond with his silenced PP7; Caverns, all four with their ZMG |
| Weapon switch | PASS: the guest goes to fists and back 4 times; on the host the gun leaves the guest's hand and comes back each time |
| Death and respawn | PASS: gun back in hand on both PCs after the respawn; no extra gun left on the floor |
| Own PC's copy of its own Bond (fists bug) | PASS after the fix: the guest's own PC drops the gun with fists and gives it back with the PP7 (4 switches), the host's own PC the same over 30 switches, both PCs agree each time; guest dies on fists and respawns with the PP7 in hand |

## 10. Spectating (j 2026-12-20: "a first person, third person and free camera spectate mode")

A Bond that is down with no respawns left (Respawns row 0, or its limit used) watches a living teammate 2.5 s after
its death, until no teammate is left or the mission ends. Fire / aim (left / right click, or the D-pad) pick the
next / previous teammate, A (E) changes the view: first person (the teammate's own view), third person (behind
the teammate; the right stick or mouse turns round it), free camera (left stick / WASD flies where the camera
looks, right stick / mouse turns). A line at the bottom names the player watched and the buttons. Cvar
`ge_coop_spectate` (Debug, on). Test command `HARM=x` damages a copy's Bond through the game's damage call, so the
other PCs see the death (the old `DIE` kills it on its own PC only).

| Test (Dam, Respawns 0) | Result |
|---|---|
| 2 copies, guest down | PASS: watches the host 2.5 s later; first person = the host's picture without the gun and ammo; no red screen, no "no respawns left" box |
| Third person | PASS: behind the host, 150 units; turned half way round it stays between the host and the shutter, clear of the wall |
| Free camera | PASS: flies (sticks), stops 24 units short of walls and 30 above the floor |
| The death screen's fade (red, black 5 s later) | PASS after a fix: cancelled while spectating (seen as red in third person before) |
| 3 copies, C down: RT / LT | PASS: C switches host -> guest B -> host -> B -> host; each picture is that player's own view |
| The watched Bond goes down | PASS: C sees the host's fall (its red screen), then watches B 2 s later; the host, out of respawns too, watches B |
| Everyone down | PASS: the last two stop watching 2 s after B's death; MISSION FAILED on every PC 1 s later |
| Old renderer (gpu_native off) | PASS: all three views (the views' places on screen are swapped for the shown turn) |
| Mouse turning, keyboard wording, a real controller | NOT RUN: test copies run with mouse look off (rig rule); keyboard wording seen (no pad connected) |
| Sound from the spectator's camera | NOT RUN (reasoned: sub_821445C0's listeners are the viewed player / the camera) |
| Teammate's gun in first person | Not possible: a player's gun model is set up on its own PC only (player+2312/+2320 are 0 on the others) |

## 11. Missions end to end, every objective by a guest (2026-12-20, j: "Missions ending, objectives complete mark for all?")

Two copies, 00 Agent (`--ge_coop_test_difficulty=2`), test god mode on both. The host stands at the start; the guest
does every objective and the exit, so everything a guest does has to reach the host. Scripts: `objdam.py`,
`objrun.py`, `objfac.py` (Pair/walk/shoot helpers in `objlib.py`). Pictures of each end screen checked.

| Mission | Result |
|---|---|
| Dam (alarms, covert modem, data backup, bungee) | PASS: alarms shot from pads 180/245/210/137; modem placed on the monitor; data backup taken with A at pad 17; statuses 1000, 1100, 1110, 1111 on both; after the bungee both PCs on the exit camera, the guest's button ends it: MISSION COMPLETE on both. Rerun on the final build (fdc5b4a) PASS |
| Dam with the data backup missed | PASS: ends "level left with objectives not complete" (as solo) |
| Runway (plane key, heavy guns + target, plane) | PASS: key walked to and taken (gone on the host too); guns tags 0/4/5 and target 1 destroyed by the test command (the PP7 can't destroy them, as in solo); plane used with A; 1111 on both, MISSION COMPLETE on both |
| Facility (lab area, Dr. Doak, 006, 10 tanks, exit) | PASS: the host spawns Doak when the guest reaches the toilets and gives his decoder to the guest; 006 met; tanks by shots, chain explosions and the test command for the 2-3 out of reach; exit room: 11111 on both, then the guest's button after the fade: MISSION COMPLETE on both |
| Objective marks for everyone | PASS: every status change above showed on the host and the guest within a second |

Fixed on the way:

| Bug | Fix | Commit |
|---|---|---|
| Every online co-op mission ended in Game Over after exactly 10 minutes (the match's default game length) | The match's "time is up" check is off in co-op | 4a81c62 |
| A guest's modem / level-script results only happened on its own PC; the host's objectives never saw them | The guest hands its level-script flags to the host | 4a81c62 |
| After Dam's bungee both PCs stayed black (the guest's "press a button" was only handled on the guest's PC) | The guest asks the host to end the level | 4a81c62 |
| Facility: the guest's own copy of the script took Dr. Doak (who only exists on the host) for dead and failed "contact double agent" for everyone | A guest may only hand over flags some objective completes on and none fails on | 03b45ae |
| Runway: the guest's PC killed the host's Bond with damage only its copy took; with both down the mission ended | Each PC works out damage for its own Bond only; the host still sends its guards' hits | 7f610b3 |
| Fog flicker while the players are apart (j saw it on the guest; both PCs, both renderers): about every other frame a PC used the other player's fog | The frame's shuffled player order starts with the player this PC shows (the once-a-frame work is done for the first player); hidden views' shader constants put back. At the bungee spot (j: most obvious there) the far mountains popped in and out of the fog every other frame; with the fix, 0 changes in 120 frames on both PCs (was 20-34 in 60) | fdc5b4a |

Known difference: a guest's script can't fail an objective any more (only complete one). A failure that only happens
on a guest's PC (say a modem put in the wrong place by the guest) leaves the objective open instead of failed; the
host's own failures still fail it for everyone.

## 12. Debrief and saves (2026-12-20, j: "Yes perfect build that": everyone credited, the solo debrief)

At the end every PC leaves the score screen after 1 s for the solo debrief (report, then statistics), then NEXT goes
back to the lobby. A completed mission is recorded in each PC's own save as a solo completion of that difficulty
(the game's own sub_82108D50: best time, easier difficulties marked done, the stage's cheat when the time beats its
target). Each PC shows its own Bond's statistics: its shots counted on its own PC, its hits and kills from the host.

| Check | Result |
|---|---|
| Dam on 00 Agent finished by the guest for real (objdam, guest does every objective) | PASS: both PCs "Mission status: Completed", all 4 objectives Completed, time 01:41 = best time, then the lobby on both |
| Forced complete (host test end) on Agent, Secret Agent, 00 Agent | PASS: both saves get Dam's time for that difficulty (in memory and the file written) |
| Fresh saves (--ge_unlock_all=false, NET_MP_XY=261,158), Dam on Agent | PASS: both saves record Dam; the guest's Select Mission then shows Facility unlocked |
| Failed match (host test end, objectives not complete) | PASS: "Mission status: FAILED" on both, the save's times unchanged |
| Second match started from the lobby after a debrief, then its debrief and back | PASS: stage loads on both, ends, debrief, lobby again; no crash |
| Statistics page | PASS: host shows its own; guest shows its own 4 shots and the 5 limb hits the host counted for it (was: the host's numbers) |
| Host lost (result 3) | Not changed: the client keeps the CONNECTION LOST score screen (there is no lobby to go back to) |

Not tested: 3-4 players through the debrief; a new cheat unlocked by a co-op time (the test copies have every cheat
unlocked); the debrief's PREVIOUS tab (any page change that is not 13/14 goes to the lobby).

## 13. Intro on every PC (2026-12-20, j: "could all players see the same cut scenes at the same time?")

Each PC plays the solo intro for its own Bond: the fly-by (the same fixed camera on every PC), the fade, the
swirl round its Bond, then first person; the PCs tell each other how far they are, and a PC that is behind presses
START for its Bond, so one player's START skips for everyone. ge_coop_skip_intro=true still skips it (local co-op
always does). Fixed on the way: the setup keeps fixed cameras for player 0 only and a second player's setup turned
the swirl points' numbers into floats a second time (swirl ran off into the sky, never ended); every Bond's tick
ran the one set of intro globals; the intro's end removed the Bond's body as solo does (crash, sub_8217E658); a
match spawn faced a random way (swirl round the wrong side of the cliffs; Bonds now face their start pad as solo);
START in the intro also opened the match's pause menu.

| Check | Result |
|---|---|
| Dam, 2 players, no skip | PASS: fly-by frames 1-461, fade, swirl 521-1115, first person at 1115/1116 on both (solo: 1117); level timers equal; no crash |
| Host's swirl against solo's (pictures) | PASS: same path, same start facing ((-1, 0), as solo); the guest's swirl is round its own start (398 away) |
| Host START in the fly-by | PASS: the guest leaves the fly-by 3 frames later |
| Guest START in the swirl | PASS: the host ends its swirl 1 frame later; both in first person on the same frame |
| 3 players, guest 2 skips the swirl | PASS: host 1 frame later, guest 1 three frames later (passed on by the host) |
| Pause menu | PASS: START in the intro opens nothing; START after it opens the match's pause (guest) |
| Debrief after an intro (coopend3) | PASS: report, statistics, lobby on both; second match fine |
| Solo, co-op off | PASS: solo intro unchanged (mode 4 at 20 s), no GECOOP lines |

4 players, natural intro (2026-12-23): Facility, Frigate, Streets, Jungle: every PC leaves the fly-by on the same frame
(within 1-2), reaches first person within 2 frames, level timers within 2; the start facing is solo's (Facility's
start faces the vent wall in solo too; Streets has its 5:00 countdown in solo too). PASS.

Not tested: a PC that loads a lot later than the others (it should be pushed through with START presses), a host
leaving during the intro.

## 14. Allies, vehicles, guest-caused failures (2026-12-23, overnight list)

| Check | Result |
|---|---|
| Jungle: Natalya at the start (j saw her gun flash nonstop) | FAIL, fixed 579efac: her script takes any chr near her for its target (sub_82126D20) and shoots it with the chr-hits-chr command; a match's Bonds have chrs (chrnum 5042 on), so she shot the host's Bond dead at once (one full-health hit) and kept shooting the body. The Bonds are left out of that search. 4 reruns: both Bonds at full health, she shoots only guards (chrs 2, 27) |
| Jungle: who Natalya stays with | PASS: within 100-600 of the Bonds, as solo (solo: she waits about 400 from Bond) |
| Jungle: the guest kills Natalya (ge_coop_test_hit by her) | PASS: 9 hits applied on the host, she dies on both PCs, objective 4 fails on both (0002) |
| Frigate: the guest kills hostages | PASS: the hostage dies on the host; flags 0x700 then 0x40000, objective 2 failed on both (0200) |
| Control: Natalya at the start | PASS: stands by the Bonds, nobody hurt. Her run to the computer later: NOT RUN |
| Archives: Natalya (body 16) | PASS for co-op: she reacts when the guest reaches her room (within about 80, script list 0x82CA0E40) and nobody shoots her: 90 s with guards fighting the guest 50-90 from her, no damage. In 2 runs she died with two guards in a guard's grenade blast: the guard threw at the guest standing beside her (god mode, not fighting back), as it would at a solo Bond. Quirk: the guest's PC shows that thrown grenade as an item and the guest picks it up at once ("took ... weapon 26") while it still explodes on the host (open, low) |
| Train: the last carriage | PARTIAL: the guest walks in, flag 0x2000 on both, Xenia fights him; after 30 s idle Natalya died and objective 1 failed on both, Trevelyan and Ourumov left as scripted (moved to the start pad, out of sight, not seen by the host standing there). Not played properly (nobody shot the captors): for the full playthrough |
| All 20 missions, 2 players, Agent, god mode, intro skipped (soak20.py: a minute of both Bonds walking and turning, then the host's test end, complete) | PASS for all 20: no crash, no chr-hits-chr on a Bond, guard counts the same on both PCs (5 to 78), objective statuses the same, the same debrief (report, menu 13) on both |
| Cradle by the guest | PASS: console (tag 0) destroyed by the guest, objective 1 done on both. The guest followed Trevelyan down (test hits, warps to pads in his view): script flags 0x1000-0x10000 on both, at his hiding spots he waits until he sees the guest (his target, the nearest Bond), the fight on the bottom platform (-37,-2480,-56), he falls: flag 0x100, the ending scene (camera mode 7, "Bond: No. For me.") on both, debrief Completed / Completed on both, saved on each PC. FAIL, fixed efd5cc0: the guest's ending had no helicopter (its +0x0C flag 0x00080000 hidden; its script runs on the host only), now sent with its position, tested. Rig: ge_coop_test_warp_chr (f7c6b30) can drop a Bond on the floor below a chr on Cradle: use pads in view |
| Streets tank | FAIL, fixed b645f01: the tank globals (0x82F1F8A0, 0x82F1F8D4 move mode..0x82F1F914) are one set and every PC ticks every Bond: the guest could not get in on its PC, and the host's PC thought the host stood on it. Now each other Bond ticks with its own copy; the driver sends the tank every frame (protocol 12, through the host), others place it and redo its matrix, collision and rooms, and nobody can get in while it is driven; the cannon goes into the hand on getting in (co-op kept the pistol, fired from the turret). PASS after: the guest drives and the host follows, the host cannot get in meanwhile, then the host drives and the guest follows, turret on both, shells from either kill guards on both, getting out gives the pistol back |

## 15. Every mission to its real end (2026-12-23, j: "get co-op testing. Find bugs and fix them", branch coop-release)

Branch `coop-release` = co-op + the 0.9.8f code. Up to seven matches ran side by side on one PC (`lane.sh`), each mission
played by a script (`missions/`): real objectives, real exit or ending, closing scene, report, on both PCs. The scripts
warp between places, use test hits on some guards and god mode except for the deaths, so these rows say that a mission can
be finished in co-op and that the PCs agree. Nobody has played them by hand, and no two real PCs were used.

| Mission | Result | Played by, deaths, limits |
|---|---|---|
| Dam | PASS | guest does every objective; also two copies on a Steam Deck |
| Facility | PASS | guest; also Steam Deck; also THREE copies (player 2 decoder and one death, player 1 tanks and exit, 11111 on all) |
| Runway | PASS | guest |
| Surface 1 | PASS x2 | guest, one death per Bond, key kept, host leaves by the vent; dish console destroyed = failed on both |
| Bunker 1 | PASS | guest, one death, both door keys kept; Boris dead / mainframes destroyed = failed on both. Never in one go on one build |
| Silo | PASS x3 | guest, a death with items kept; countdown with the real clock: nobody comes back, failed on both |
| Frigate | PASS on Agent and 00 Agent | both down together, back at the boat, 20 s there: mission goes on; guest leaves |
| Surface 2 | PASS x2 | guest cameras, mine, exit; a death |
| Bunker 2 | PASS x2 | keys on two Bonds, guest does the rest, two deaths; countdown out = failed on both |
| Statue | PASS x2 | guest, one death per Bond, recorder kept; Valentin shot = failed on both |
| Archives | PASS x4 | key held by guest or host, a death with it; Mishkin or Natalya dead = failed on both |
| Streets | PASS | guest on foot, one death per Bond, ended with either Bond dead; clock out, civilians, Valentin = failed on both |
| Depot | PASS | guest; also THREE copies x2 (11111 on all) |
| Train | PASS x2 | guest, one death |
| Jungle | PASS x2 | ended once by each Bond, one death per Bond |
| Control | PASS | also ended with the host down |
| Caverns | PASS | scientists rule for both Bonds |
| Cradle | PASS x8 | one death per Bond, falls of either, host or guest ends it; time out = failed on both |
| Aztec | PASS | guest: gadgets, tape, shuttle launch |
| Egyptian | PASS | floor puzzle, Golden Gun, all three Barons |

Bugs found and fixed on the way (root causes in the commits and in the comments at each fix):

| Bug | Commit |
|---|---|
| Serious: once every Bond had died once, no mission could end (AI "is Bond dead" gave exit scripts up for good) | 047c747 |
| Serious: Frigate's start is its exit, a respawn there failed the mission | 9b7604a |
| Mission failed with everybody down although respawns were left | 9b6d7c3 |
| Guest crash after Bunker 1's key throw: guards kept in the room lists after they were gone (likely cause; not reproduced since) | 58093a0 |
| System Link refused on Linux (ports below 1024), every LAN match | a5ef0ad |
| Host stopped hearing guests after one of 3-4 quit | 9b6d7c3 |
| Keys on two Bonds (Bunker 2's safe), guests' kills and civilians not counted, objects damaged twice, doors that start open | d90a57e, cb777cf, a5ef0ad, 669b740, 047c747 |
| Gadgets in a match, Aztec's tape, items a guard gives (Mishkin's key, Doak's decoder), Streets' warnings | bd0eb7f |
| Thrown gadgets became timed mines on the other PCs (Silo's plastique, Frigate's tracker); expired countdowns blew respawned Bonds up for ever | ce72a67 |
| A fall on Cradle failed the mission for all; closing scenes cut short on the slower PC, Depot's train door | 9b7604a |
| Respawn at the level's start where no pad is open near the teammate | 85a46ff (42 respawns: 40 beside him) |
| The message line lost every second text and showed old ones (one queue per PC, ticked once per Bond) | 63e00a2 |
| Facility: a guest's decoder opened the door on his own PC only; Trevelyan's talk began again while a teammate waited at that door | 63e00a2 |
| Cradle's closing scene: a black picture on one PC through the fall (fades went to the guard's target, not to the PC's own Bond); another scene on a guest who ends the mission; Trevelyan left the last platform | 63e00a2 |
| Statue: Mishkin's men never came while a Bond waited near the start | 63e00a2 |
| Bullets of a guard shooting at a GUEST counted twice on what stood behind him (a5ef0ad compared the wrong return address): Dam's mainframes gone in half a second, data backup failed in 3 of 4 Deck runs | 7c6ac92 (strayshots.py: 250 a bullet, 0.1 s apart, for guest and host) |
| What a guest blew up exploded twice on every PC; things near took the damage of both and the guest's own word (747 for 313) | 7c6ac92 (strayshots.py blow: 250 to 313 for guest and host) |

Without co-op, same build: solo Dam, Facility (solo.py), Runway earlier; a normal System Link match with four deaths and
respawns (versus.py): PASS.
| A remote mine stuck on an object stayed on the other PCs' screens for good after it went off: the match's report looks only at props lying in the level | the commit after 7c6ac92 (missions/lane5/detloop.py: 13 such mines in 80 rounds, none left) |

Not a co-op fault: a guard's stray burst can still destroy Dam's mainframes or set off a barrel beside Dr. Doak (seen in
co-op with each bullet counting once; that solo does the same is read from the code, not tested)
(objfac.py may put the guest on the barrel at pad 247). Shoot the guard first.

Not a fault: a trigger pull does nothing while that Bond is being hit (player+508 >= 0). The solo game's rule, kept in co-op
(player count 1 at 820BA958); it made 3 of 39 detonator pulls look lost, all three during a hit.

Not a fault: a hit from a guard pushes a Bond up to 2 m away from him, also one who touches nothing. The game's own push
(player+652/+660, 2.0 along the bullet's way, once per damage flash); driftwatch.py measured 75 on Dam: never more than 2.0,
host and guest alike. 6 of objdam.py's 30 modem throws missed: in the 4 whose place was printed the guest had been pushed off the
pad the script aimed from (the first 2 were not printed). A throw from the pad landed 18 of 18 times (modemloop.py, host and guest).
With objdam.py putting him back before he throws: Dam 12 of 12 with 1111 on ee9c7b4, two copies on one PC.

Drone guns and hats (44168e6, 2026-12-24; dronegun.py, hats.py, broken.py):
- A drone gun turned to each PC's own Bond. The host now chooses one Bond for each gun (the nearest it can aim at, and it stays
  with him) and every PC turns it to him; his own PC takes the damage, so a gun shoots at one player at a time. Both PCs had the
  gun within 5 degrees of each other 38% of the time before; on 44168e6, with three players in the match (host and first guest compared), 96% in Jungle and
  98% in Aztec, and 98% in Aztec with two; the worst single step 81%.
- Bug 63: a drone gun the host destroyed went on turning and firing on the guest's PC (the match's damage message sub_820E16F0
  leaves out what sub_820E3598 does next for drone guns, cameras, monitors and gas tanks). 18 objects in Facility, Jungle and
  Surface 2, broken by host and guest in turn: the same on both PCs.
- A hat shot off flew away from each PC's own Bond at a random speed. The host chooses the throw. 28 hats on Frigate shot from
  close up: median 1 and 3 units apart, most 113 (the guard drawn on one PC only, so the hat starts up to 18 units aside and may
  then hit something else); 65 to 419 before.
- Regression on 44168e6: Dam 1111 (3 of 3), Facility 11111 (twice), normal System Link match, solo Dam and Facility: fine, no
  crash. On a Steam Deck (native Linux build of bd51e56, two copies there): Dam 1111 twice, Facility 11111, no crash.

Two real machines (2026-12-24, twopc.py): a Windows PC and a Steam Deck on one home network (ping 1 to 6 ms), 44168e6 on both:
- Deck hosts, PC joins: Dam 1111, mission complete on both. PC hosts, Deck joins: Dam 1111 and Facility 11111, mission complete on
  both. No crash. The guest did every objective by script, both Bonds in god mode; nobody has played by hand.
- Drone guns (Jungle, PC hosts): within 5 degrees of each other 85% of the time, median 0.7 (the two machines are read one after the
  other, so a turning gun reads a little apart). Worst step 11%: a guest at the edge of a gun's view, the host's gun mostly not firing.
- Speed: 60 pictures a second on both when the PC hosts; the Deck hosting Dam ran at 54 to 59, with the test reading its memory.
- Windows Firewall has to allow the game on the PC, to join as well as to host: without it the Deck heard the PC but its answers were
  blocked, and the match list stayed empty.
- LAN Address (Online Settings) not set, on a PC that also has Radmin VPN: the game announced the Radmin address only. A guest
  without Radmin found the PC's match but could not join (every System Link match). Joining the Deck's match worked, but the guest
  opened its co-op channel on the Radmin address, so its shots and objectives never reached the host. FIXED in 9baea40: every copy
  announces its other private addresses too (XNADDR abOnline), the others use the one its packets come from, and the co-op channel
  listens on every network. Tested with nothing set: Dam 1111 with the PC hosting and with the Deck hosting, a normal match
  between the two (four deaths, the same on both); with addresses set: Dam 1111 and a normal match, two copies on one PC.
- Bug 64: setup's "Allow LAN play through Windows Firewall" let in UDP 1000-1001 only. A host with that rule got no HELLO on 41007:
  the match ran, but guards, shots and objectives were not shared. The rule now has 41007 too, an old rule counts as not there (the
  tick is off; ticking it replaces the rule), and the host sends to each PC of the match first, so that the guest's packets come in as
  answers. ge_coop_test_firewall drops packets from addresses this PC has not sent to: 2 (the host does not send first) nobody joins,
  1 the guest joins after 0.6 s. The port text was tried on a rule object that was not added to the firewall. NOT tested: a real rule
  made by setup, and Windows Firewall itself letting the answers in.
  Not tested: two PCs that both have Radmin, three machines, the host leaving a match with nothing set. Both copies need this version.
All 20 missions again on the version that goes into 0.9.9 (2026-12-24, dac6049 and bd27b8c; missions/all20.sh: two copies on one PC, up to
eight matches side by side, about 60 pictures a second in all of them). No crash in any run.
- Passed the first time (14): Dam, Facility, Runway, Surface 1, Bunker 1, Frigate, Surface 2, Statue, Streets, Jungle, Control, Caverns,
  Cradle, Egyptian. After another try: Silo (bugs 65 and 66), Aztec (floppy missed), Bunker 2 (cameras missed), Depot (the match loaded
  too slowly for the script), Archives (a guard shot Natalya twice, third try passed).
  Train, 00 Agent, failed six times on how the script played and passed twice in the next four runs with m_train.py corrected (11111 on
  both PCs): the train blows up about 95 s after the rescue, the password is there after 75, and whoever is still on board dies.
- Again on bd27b8c, with the two fixes below: Dam 1111, Facility 11111, Streets 111, Silo 11111, Train 11111 twice, Caverns 11111 once in four.
  In the other three Caverns runs four or five scientists were really killed and the objective failed, as it should: the guest's warning
  shots went through the first one's head (the log has the hit) and the radio's blast took the two beside it. Not looked into further.
- Bug 65: Silo's closing scene blows up the last tank with the plastique on it; two scientists beside it counted as killed by the Bonds,
  and a mission that was already won ended as failed (11112). Casualties no longer count while a scene plays (sub_820A66A0). Silo 11111 after
  it. Whether the solo game does the same was not checked.
- Bug 66: planted plastique that is hit goes off, and the explosions around Bond never stop (sub_820B5808). Only the PC whose copy was hit had
  them; its Bond came back into them again and again, the others played on. Now every PC gets them and nobody respawns. Tested by setting
  its fuse to 0, as a hit does, on the host's PC and on the guest's: both Bonds down, mission failed on both, 8 s later.
- Test traps on Train: START after a hit that did not kill opens the pause menu, and everything pressed after that goes there; a hit pushes
  the guest out of the watch laser's reach. m_train.py looks after both now.
Test traps: --ge_coop_test_god only refilled the health, one big explosion still killed the Bond (it now caps the hit); two
copies started in the same instant can crash at once (two of eight on 04:13: probably the same name, a clock tick, for their guest memory).

Seen, small, open: (a bullet's tracer hanging in the host's Depot scene was the fault of section 16, fixed);
Frigate's hostage 53 stood 408 higher on the host once; two
dropped weapons only on the host once (Bunker 1).

## 16. A teammate's shots on your screen (2026-12-24, j: "I also saw the watch laser stay there")

Two faults, both only in what a PC shows of another PC's Bond (`tracers.py [host|guest]`, Train, two copies):

- The tracer of a teammate's last shot stayed on screen for good, with every gun (seen before in a Depot scene, section 15); the watch laser is the one that catches the
  eye. The prop tick ages the tracers on a Bond's body only with more than one player (0x820CF730, a rule site that answered
  1). FIXED. The watch laser's lasts one picture and arrives just before that tick, so with that alone it was never drawn
  (0.2 ms): a teammate's now gets its one picture (16 ms a shot, as on the shooter's own PC).
- A teammate in the mission's costume (the host, unless he picks a character) fired without tracer, bullet marks or sparks on
  the other PCs. His hands stay locked there (his body lives in the gun's buffer), so his muzzle stayed 0, 0, 0 and the
  match dropped the shot (sub_8216E1D0). FIXED: worked out from his eyes, within about 5 units of the muzzle on his own PC.

Tested with two copies: tracers.py both ways at 60 and at Frame Rate 120 (gone after the last shot, every shot that was fired seen on
the other PC), pictures of both beams, Train, Facility and Dam to their ends (all objectives on both, no crash), versus.py (a normal
match: no co-op code). Not on Linux.

## 7. Regression

| Area | Result |
|---|---|
| Solo campaign, co-op off (solo.py: menus, Agent, intro skipped, Bond walks) | PASS: Dam (walked 608 units, 36 guards), Facility (291, 64), Runway (332, 10); no co-op code ran (no GECOOP stage line), no crash. Rerun after the rules work (a654c23): Dam, walked 612, 36 guards, no co-op lines |
| Competitive System Link (2 copies, normal match, co-op row off) | PASS: map loaded on both, both Bonds moved and each copy saw the other's Bond within 1 unit, no co-op code ran, no crash. Rerun after a654c23: no co-op rule lines, hands normal |
| Lobby creation, join, back to the lobby, next match | PASS: every co-op run above goes through the real lobby (create, join, READY, START, Game Over -> lobby) |
| Keyboard and mouse, controller | NOT RUN: the rig sends input through the debug pipe; real devices need a person (rule: no automated keyboard input on this PC) |
| Graphics settings | NOT RUN in this pass; co-op changes no rendering code (reasoned) |
| Local split-screen multiplayer | NOT RUN in this pass |

## Outstanding issues

| Issue | Severity | Status |
|---|---|---|
| Objectives completed end to end in co-op | high | PASS for all 20 missions by script with two copies, Facility and Depot with three (section 15), Dam and Facility also between a PC and a Steam Deck; not played by hand |
| Failures caused by a guest, allies and vehicles | medium | PASS (sections 14, 15), copies on one PC; two real machines: only Dam and Facility |
| A drone gun can look still on the other PC: each PC aims it at its own Bond | low | FIXED 44168e6 |
| Some guards drawn without their gun on the guest (j's pictures, Dam computer room, before fdc5b4a): guns held on both PCs, and in ~20,000 frames replaying that run (fixes off and on) every guard drawn had its gun model drawn (ge_model_draw_fixes counts) | medium | open, not reproduced |
| A guard's thrown grenade is an item on the guest's PC: the guest picks it up at once while it explodes on the host (Archives) | low | FIXED c562137 (its fuse is sent; it goes off on the guest too) |
| LAN versus probably has the same fog flicker when players are apart (same shuffle); the fix is co-op only | low | open, reasoned |
| Frigate with 3-4 players: two start spots, pairs start on one (all walk off) | low | PARTIAL |
| Guest-triggered script zones may not reach the host (design question 5) | medium | FIXED a654c23, tested (section 8) |
| Mission items lost on death (design question 3) | medium | FIXED a654c23, tested (section 8) |
| The other Bond holds no gun in third person | low | FIXED (section 9) |
| A Bond's own body kept its gun in hand on its own PC after switching to fists (the put-away gun is only marked to go, and that body is not ticked in first person; never seen on screen: the co-op death view is first person too) | low | FIXED (section 9) |
| Local split-screen co-op (old spike, not online) still has the hand lock and hides the other Bond | low | open (online only was changed) |
| Bandwidth ~0.8 MB/s per guest | medium for internet play | tested on loopback |
| Memory: +7-8 MB per mission change in the 4-copy sweep, +1-3 MB (and one +68 MB step at Silo) in the 3-copy soak | low | watch in a longer soak |
| Commits 65fb0f6 and 585b4a4 don't build on their own (fixed by 2aa90d3, history not rewritten as asked) | low | noted |

## Rerunning

From this folder (copies in `mp-test\COOPA..COOPD`, results in `%GE_COOP_RESULTS%`):
`NET_STAGE=33 bash coopn.sh <N> <tag>` starts N copies in a co-op match; then `sweepn.py`, `netcond.py` /
`qa_net.sh`, `disc.py`, `rules.py`, `fuzz.py`, `clonekill.py`, `bondhit.py`, `longsoak.py`, `solo.py`, `invdump.py`,
`lookall.py`, `objdam.py`, `objrun.py` (NET_STAGE=35), `objfac.py` (NET_STAGE=34)
(each file's first lines give its usage). `missions/README.md`: the scripts that play whole missions. `stopcopies.ps1` stops the test copies only.
