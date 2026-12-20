# Troubleshooting

Settings are kept in `resources\userdata\ge.toml` in the GoldenEye 007 folder (`resources/userdata/ge.toml` on Linux), or in your own folder if you chose one in setup. Close the game before editing it. Logs are in `resources\runtime\logs` (`resources/runtime/logs` on Linux).

## Setup won't accept my package

- Use the package file itself, named `30BA92710985645EF623D4A6BA9E8EFFAEC62617`, copied from your own Xbox 360. You can also drop it, the folder holding it, or the folder you extracted it to onto the setup window.
- Only the GoldenEye 007 XBLA package with Title ID `584108A9` and the supported build is accepted. Other builds of the game are refused.
- Extract the game somewhere you can write to, not Program Files.

## Windows SmartScreen warning

The game isn't signed, so SmartScreen may warn about it the first time. Choose **More info → Run anyway**.

## Graphics problems

If something looks wrong or the game won't start with the native renderer, switch to the previous (classic) renderer by adding this line to `ge.toml`:

```toml
gpu_native = false
```

Remove the line to go back to the native renderer.

## Stuttering, freezing or slow performance

1. Close the game and open `ge.toml`.
2. Add `performance_diagnostics = true`.
3. Start the game, reproduce the problem and close the game.
4. Attach the newest `ge_NNN.log` from the logs folder to your report.
5. Set it back to `false` afterwards.

On a Steam Deck OLED, set the screen to 60 Hz while playing (see [Steam Deck setup](steam-deck.md)).

## NPCs getting stuck or a mission not progressing

Do the same with `npc_path_log = true` instead, and attach the log.

## LAN matches don't show up

See [Multiplayer setup](multiplayer.md).

## Stereo audio output

If your speaker setup needs a stereo stream for system-side upmixing, add
`audio_force_stereo = true` to `ge.toml` while the game is closed and restart
it. This requests stereo output; the audio backend may still choose another
device format. The downmix combines the front, center and rear channels and
omits the original LFE channel, so some effects may sound different.

On Linux, if the crossover is configured in `pipewire-pulse.conf.d`, select
**Stereo (Requires Restart)** under Help & Options → Audio Settings → Output and restart
the game. This uses a stereo stream through the PulseAudio compatibility
backend, allowing its existing crossover settings to apply. Alternatively, set
`audio_pulse_crossover = true` in `ge.toml`. This does not configure a crossover.

## Linux build problems

The Windows release also runs under Proton, if the Linux version gives you trouble on your system. When reporting a Linux problem, mention your distribution and graphics card.

## Still stuck?

[Open a GitHub Issue](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/issues), describe what happened and attach the newest log.
