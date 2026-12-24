# Mission scripts for the co-op test rig

Each script plays one mission (or one part of it) in a running match and prints what every PC had: objective status,
script flags, positions, cameras, the report. They walk and shoot through the pipe files, warp between places and use
the ge_coop_test_* settings, so a pass says the mission can be finished and the PCs agree, not that it was played by hand.

`play.sh <lane> <stage> <difficulty> <tag> <laneN/script.py> [args]` starts the match and the script. A script's first
lines say which arguments it takes. Libraries differ per folder (each test agent grew its own), so keep a script with its folder.

`all20.sh <prefix> "<lanes>"` plays all 20, each lane taking the next mission of the queue; `ONLY="silo train"` plays just those,
`JOIN=1` adds lanes to a run already going. One line per mission goes to `mp-test/<prefix>-summary.txt`.

| Mission (stage) | Script |
|---|---|
| Surface 1 (36) | lane8/surface1.py, lane1/surface1.py, lane1/s1end.py (ending only) |
| Bunker 1 (9) | lane1/bunker1.py, b1dt.py (data thief), b1crash.py (key throws) |
| Silo (20) | lane1/silo.py (SKIP=false), timeup.py (countdown), lane7/silo_agent.py |
| Frigate (26) | lane1/frigate.py (SKIP=false), frres.py, lane7/frback.py (respawn at the start) |
| Surface 2 (43) | lane2/surf2.py, lane4/surf2.py |
| Bunker 2 (27) | lane2/bunk2.py, safe2.py (two keys), exitback.py |
| Statue (22) | lane8/statue.py, lane2/statue.py, stend.py (ending only) |
| Archives (24) | lane2/arch.py |
| Streets (29) | lane3/m_streets.py, civ.py (civilians) |
| Depot (30) | lane8/depot.py, lane4/depot3.py (three copies) |
| Train (25) | lane3/m_train.py |
| Jungle (37) | lane3/m_jungle.py |
| Control (23) | lane4/control.py, ctlend.py, lane5/ctldead.py (host down at the end) |
| Caverns (39) | lane4/caverns.py |
| Cradle (41) | lane3/m_cradle.py, lane7/crscene.py (closing scene), crstay.py (Trevelyan stays on his platform), lane6/crfall0.py |
| Facility (34) | ../objfac.py, lane4/fac3.py, dec3.py (decoder), alec3.py (Trevelyan's talk), three copies |
| Dam (33) | ../objdam.py |
| Aztec (28) | lane8/aztec.py, gadget8.py |
| Egyptian (32) | lane8/egyptian.py, eg_w.py |
