# Multiplayer setup

GoldenEye 007 plays multiplayer over a LAN: your home network, or a virtual LAN that joins PCs over the internet. You don't enter an IP address or forward any ports. The game finds matches on the network by itself.

Virtual LANs that work: **Radmin VPN**, **ZeroTier** and **Hamachi**. Tailscale doesn't pass on the broadcasts the game uses to find matches, so it won't work.

## Playing a match

1. Every player runs the same version of the game, joins the same network (for a virtual LAN, the same Radmin VPN, ZeroTier or Hamachi network) and can ping the others.
2. Let the game through the firewall:
   - **Windows:** tick **Allow LAN play through Windows Firewall** in setup (hold **Shift** while starting the game to open it) and click **Play**. Windows asks for permission once. Or, when Windows Firewall asks, allow GoldenEye 007 on **both Private and Public** networks (virtual LANs usually count as public). If you missed it, open *Windows Security → Firewall & network protection → Allow an app through firewall* and tick both for every GoldenEye 007 entry.
   - **Linux:** if a firewall is running, allow UDP ports 1000 and 1001.
3. The host chooses **Multiplayer → LAN or Virtual LAN → Create Match**. The others choose **Join Match** (the list keeps refreshing).
4. In the lobby, the host points the crosshair at **START** and presses A (E on the keyboard).

## Still can't see the match?

- The game uses UDP ports 1000 and 1001, so any other firewall or antivirus software must allow them too.
- **Help & Options → Online Settings** shows **This PC's Address**. On Automatic, the game picks a Radmin VPN or Hamachi network itself. For other virtual LANs, or if it shows the wrong network, set **LAN Address** to your virtual LAN. The game restarts when you leave the page.
- Playing on a home network while Radmin VPN or Hamachi is connected? Disconnect it, or set **LAN Address** to the home network on that PC.

## Reporting a LAN problem

In the newest log in `resources\runtime\logs` (`resources/runtime/logs` on Linux), the `[lan-check]` lines (Windows) show the PC's networks and its Windows Firewall rules for the game, and the `[lan]` lines show which address the game used and whether anything arrived from the other PC. Please attach that log from each PC when you [report a problem](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/issues).
