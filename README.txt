HITMAN NATIVE TRIGGER BRIDGE v0.3 (experimental; source)

Purpose:
Restore the game-owned native DualSense effects from the original repository
using the actual loaded weapon configuration, not a DSX profile. This is
NOT recovered PS5 activation code. The controller state machine (when to
enable and disable) is reconstructed and has not been compared to PS5.
No gameplay/input bindings, damage, timing, or game data are changed.

What has been verified:
- Previous probe recorded 21 samples from your Cherryballer, all matching
  the 15 repository values exactly. Offset 0x1cd through 0x1db is verified
  in the live accessor for that item.
- Exact PC executable disassembly reads and stores four native Sony handles
  at image-relative location 0x30da950. The bridge reads those, not a guessed
  handle, and does not initialize, open, or close a competing connection.
- Original 120-byte Sony API command format and empty effect previously
  tested on your hardware. The encoder handles original mode 0 (off),
  mode 2 (weapon) and mode 3 (vibration). Mode 2 does not accept a frequency
  field and mode 3 does not accept an end-position field. Those unused
  repository values are not repurposed. Unsupported strength 10 (3 of 782
  configurations) is rejected as-is, never clamped. The original empty
  and left profiles are also read from game memory.
- Portable command encoding unit tests passed in Linux. The Windows
  plugin has NOT been compiled or executed yet. The build script runs
  encoding tests again after compilation.

Inferred pilot behavior:
- v0.3 uses a drawn, locally owned firearm verified by its live equip or
  fire event, with the game window foreground, the game unpaused and a
  single connected wired DualSense. Holding L2 is NOT required. Drawing a
  gun should establish R2 resistance before a hip-fire shot. Aim events
  and L2 state are now telemetry only. The bridge uses the same original
  profile for both aimed shots and hip-fire; no new resistance or vibration
  values are introduced.
- v0.1 log proved its world-inventory revalidation rejected weapons even
  after their owner/profile had been verified. v0.2 removes this redundant
  check and caches only owner-checked event snapshots, never dereferencing
  a retained weapon pointer during frame updates. The cached profile is
  cleared by unequip/swap/holster and scene/owner changes. The exact event
  coverage for every possible gameplay state is still being tested.
- Loaded / empty profile selected using the most recent magazine observation
  or magazine setter event, 50 ms polling. If the game does not dispatch
  that setter, updates depend on subsequent equip/fire/reload events and
  can lag. Drawn-weapon activation and polling interval are engineering
  decisions. Native PS5 hip-fire, precision aim and transition timing have
  not been verified. A swap event can clear the cache until the next equip
  or locally owned fire event restores it.
- Resets are attempted on holster/unequip/swap, pause, focus loss,
  scene teardown, unload, missing/ambiguous controller or invalid profile.
  Aim release no longer resets the effect while a weapon remains drawn.
  Reset failure disables the bridge; unplug the controller if tension remains.
- Ctrl+F10 while game has focus disables the bridge for the rest of that
  session. Do not force a resistant trigger. If game crashes or hangs, unplug
  the USB cable to clear persistent effects. Abnormal teardown cannot
  guarantee a reset. Avoid simultaneous DSX or other controller effect tools.
- First-shot fallback: if the equip event cannot resolve the profile, the
  verified fire hook can capture it. If no owner-checked snapshot exists,
  the bridge refuses output. Additional PAD, L2 and POST SET log lines show
  which native checks succeed/reject. v0.1 never reached the setter; v0.2 proved the bridge works.
- The bridge requests native pad state to confirm the controller is
  connected (L2 is logged only) and does not inject or alter input.
  v0.2 was physically tested successfully: 27 successful SET calls
  (19 loaded mode 2, 5 loaded mode 3, 3 empty mode 2), 25 successful resets,
  no logged Sony API failures. v0.3 has not yet been built/tested on Windows.

Build:
1. Extract this ZIP into your existing bridge source folder, replacing the
   original source/build scripts. Reuse the existing sdk/ and build/ folders.
   Otherwise, copy the same DevPkg-ZHMModSDK.zip next to Build.cmd.
2. Double-click Build.cmd (same installed Visual Studio Build Tools).
   It downloads Microsoft DirectX-Headers if not already in its build cache,
   compiles and runs codec tests. If it fails, upload build-log.txt.
   It does not install or modify the game.
3. Close Hitman. Copy the newly built build\Release\HitmanNativeTriggerBridge.dll into
   HITMAN 3\Retail\mods. Use the matching Dec 11 SDK release you supplied.
   Back up mods.ini first; remove [hitmantriggerprobe] for this test and add
   [hitmannativetriggerbridge]. Keep other optional SDK mods disabled.
   No edits to HITMAN3.exe, libScePad.dll, or RPKG files are needed.
4. Steam Library -> HITMAN -> Properties -> Controller -> Disable Steam
   Input for this game (native USB connection). Close DSX/DS4Windows if open.
   Connect only a single USB DualSense, not Bluetooth.
5. Start an offline training mission. Draw a weapon without holding L2
   and gently test R2. Try hip firing, aimed firing, releasing L2 while
   still holding the drawn weapon, reloading, swapping and holstering.
   Confirm resistance turns off when holstered and in the pause menu.
   If tension persists unexpectedly, unplug the controller and stop testing.
   If no effect happens until the first shot, note that; the live fire
   hook can recover the profile as a fallback.
6. Close the game and send %TEMP%\HitmanNativeTriggerBridge.txt, and your
   observations. Do not keep testing if resistance does not clear.
7. To uninstall, close game, remove the new DLL and remove its mods.ini
   section; leave SDK and original game files untouched.

Exact SHA256 compatibility lock (checked automatically in-game):
HITMAN3.exe: 2856380e426639af0f3326140cc8081cd08b943ffab002fed2f5aef0fdf24f8f
libScePad.dll: 9fef0708ce651b6d54cdf382a954351c69b8902d3b6c2dedce57ad4d48db9727
ZHMModSDK.dll: 806d67f3f6d5cd642f2ce96f4980f9a0dcce098b5b6b360e24e80a7bd1fba4a6
If any differ, mod logs STOP and sends no native motor commands. Do not
bypass this check; send the log instead.

References:
- Native API structure: Valve Proton's public isteamdualsense.h,
  https://github.com/ValveSoftware/Proton/blob/proton_11.0/lsteamclient/steamworks_sdk_155/isteamdualsense.h
- SDK: https://github.com/OrfeasZ/ZHMModSDK
- Original values and disassembly: the game files and log you supplied.
