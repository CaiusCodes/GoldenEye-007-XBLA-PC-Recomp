# Multiplayer setup

GoldenEye 007 plays multiplayer over a LAN: your home network, or a virtual LAN that joins PCs over the internet. You don't enter an IP address or forward any ports. The game finds matches on the network by itself.

Virtual LANs that work: **Radmin VPN**, **ZeroTier** and **Hamachi**. Tailscale doesn't pass on the broadcasts the game uses to find matches, so it won't work.

## Playing a match

1. Every player runs the same version of the game, joins the same network (for a virtual LAN, the same Radmin VPN, ZeroTier or Hamachi network) and can ping the others.
2. Let the game through the firewall:
   - **Windows:** tick **Allow LAN play through Windows Firewall** in setup (hold **Shift** while starting the game to open it) and click **Play**. Windows asks for permission once. Or, when Windows Firewall asks, allow GoldenEye 007 on **both Private and Public** networks (virtual LANs usually count as public). If you missed it, open *Windows Security → Firewall & network protection → Allow an app through firewall* and tick both for every GoldenEye 007 entry. If you ticked the setup option in a version before 0.9.9, open setup, tick it again and click **Play**: the new rule also opens the port co-op missions use.
   - **Linux:** if a firewall is running, allow UDP ports 31000 and 31001 (and 41007 for co-op missions). Linux keeps ports below 1024 from normal programs, so the game uses these there instead of 1000 and 1001. Matches between Linux and Windows need 0.9.9 or later on every PC.
3. The host chooses **Multiplayer → LAN or Virtual LAN → Create Match**. The others choose **Join Match** (the list keeps refreshing).
4. In the lobby, the host points the crosshair at **START** and presses A (E on the keyboard).

A match holds 4 players unless the host raises **Max Players** to 6 or 8 on the match settings page. For more than 4, every player needs 0.9.10 or later. **Recommended Max** shows when the map is small for that many.

## Co-op missions (Experimental)

Two to four players can play the solo missions together, each on their own PC with a full screen. It uses the same LAN or virtual LAN as a normal match, and every player needs the same version of the game.

1. The host creates a match as above and selects **Scenario** on the match settings page, then **Co-op Campaign (Experimental)** at the bottom of the list.
2. The co-op lobby opens. The host picks the mission, difficulty, respawns (unlimited, none, or a number per player), whether pickups are shared or separate, and **Friendly Fire** (on: players' shots and explosions hurt each other). The other players see the same page and press **READY**.
3. **START**, at the bottom right, is grey until every player is ready. After a mission everyone comes back to this lobby, so the host can pick the next mission there.
4. During a mission, **Back** on a pad or **Tab** on the keyboard shows each player's guard kills and deaths.

Any other scenario turns co-op off again. Co-op is new, and so far it has mostly been tested by script, so please report what goes wrong, with the log from each PC. There is no split-screen co-op.

## Still can't see the match?

- The game uses UDP ports 1000 and 1001 (31000 and 31001 on Linux), and 41007 for co-op missions, so any other firewall or antivirus software must allow them too.
- **Help & Options → LAN Play** shows **This PC's Address**. On Automatic, the game picks a Radmin VPN or Hamachi network itself. For other virtual LANs, or if it shows the wrong network, set **LAN Address** to your virtual LAN. The game restarts when you leave the page.
- Playing on a home network while Radmin VPN or Hamachi is connected? When every PC has 0.9.9 or later, the players find an address that works by themselves. If a match still can't be joined, disconnect the virtual LAN, or set **LAN Address** to the home network on that PC.
- PCs joined by a cable or a switch with no router work too, when every PC has 0.9.11 or later. Windows gives them addresses that start with 169.254, which older versions skip: they show 127.0.0.1 as **This PC's Address** and can't join each other.

## Reporting a LAN problem

In the newest log in `resources\runtime\logs` (`resources/runtime/logs` on Linux), the `[lan-check]` lines (Windows) show the PC's networks and its Windows Firewall rules for the game, and the `[lan]` lines show which address the game used and whether anything arrived from the other PC. Please attach that log from each PC when you [report a problem](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/issues).
