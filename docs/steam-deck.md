# Steam Deck setup

The Steam Deck uses the [Linux release](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/releases/latest/download/GoldenEye-007-Linux-x64.tar.gz). It's a native Linux program, so it doesn't need Proton.

1. In desktop mode, download the Linux release and extract the **GoldenEye 007** folder somewhere you can write to, such as your home folder.
2. Copy your GoldenEye 007 package (the file named `30BA92710985645EF623D4A6BA9E8EFFAEC62617`) into that folder, or into Downloads, so it's found automatically.
3. Run `GoldenEye 007.sh` once. Setup imports the game data from your package; choose your options and click **Play**. Close the game when the menu appears.
4. In Steam, choose **Games → Add a Non-Steam Game to My Library**, click **Browse**, set the file type to **All files** and pick `GoldenEye 007.sh`.
5. Don't set a Proton version for it. Back in Game Mode, GoldenEye 007 is in your library and plays with the Deck's controls.

## Tips

- The game runs at 60 FPS. On a Steam Deck OLED (90 Hz screen), set the refresh rate to 60 Hz under **Performance** in the Quick Access menu for the smoothest motion. Keep **Help & Options → Display → Frame Rate (Experimental)** at 60 on the Deck: in busy levels its processor has room for only some of the extra pictures.
- The first time each level loads, its shaders are prepared on your Deck, which takes a few seconds. They're kept for next time.
- To update, choose **Help & Options → Check for Updates** in the game, or extract the new Linux release over your GoldenEye 007 folder in desktop mode. Your imported game, saves and settings are kept, and the Steam shortcut keeps working.
- If the sound stops after you switch between stereo and 5.1 output while playing, close the game and start it again.
- Saves and settings are in `resources/userdata`, logs in `resources/runtime/logs`.

Something not working? See [Troubleshooting](troubleshooting.md).
