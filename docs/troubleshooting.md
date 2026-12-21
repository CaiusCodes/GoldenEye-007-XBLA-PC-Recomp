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

## Sound options

Help & Options → Audio Settings has three rows under the volume bars. They take effect
straight away, while the game runs, and are saved in `ge.toml`:

| Row | `ge.toml` key | Values |
|---|---|---|
| Speakers | `audio_speakers` | `0` Surround (default), `1` Stereo, `2` Mono |
| Bass in Stereo | `audio_stereo_bass` | `false` (default) / `true` |
| Mute When Unfocused | `audio_mute_unfocused` | `false` (default) / `true` |

- **Surround** is the game's own 5.1 mix on a surround device. On stereo speakers or
  headphones it is folded to stereo, as it always was.
- **Stereo** always opens a stereo stream and uses the same fold. Choose it when your
  system does its own upmixing or crossover from a stereo stream. On Linux the game then
  asks SDL for its PulseAudio driver, so a crossover set up for PipeWire's PulseAudio
  server (`pipewire-pulse.conf.d`) applies to the game. If that driver can't be used, the
  game falls back to SDL's usual driver and says so in the log. The game does not set up
  a crossover itself.
- **Mono** folds everything to one channel.
- The stereo fold leaves out the bass (LFE) channel, as standard stereo downmixes do.
  **Bass in Stereo** adds it back (at -6 dB, with the whole mix a little quieter so loud
  bass can't clip). It changes Stereo, Mono, and Surround on a stereo device; true 5.1
  output already has the bass channel.

The log shows what was opened, for example
`audio endpoint '...': 2 ch, 48000 Hz, ...; submitting 2 ch` and
`audio: speakers Stereo, SDL driver pulseaudio`.

## Linux build problems

The Windows release also runs under Proton, if the Linux version gives you trouble on your system. When reporting a Linux problem, mention your distribution and graphics card.

## Still stuck?

[Open a GitHub Issue](https://github.com/CaiusCodes/GoldenEye-007-XBLA-PC-Recomp/issues), describe what happened and attach the newest log.
