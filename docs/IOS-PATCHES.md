# Patches to iOS's own code (hosted)

`host/iospatches.py` lists them; `host/mkboot.sh` turns the list into byte patches, and `xnu-run` applies those with `iospatch`
(`host/iospatch.c`) to the snapshot of the root disk before XNU starts. The changes live in RAM: the partition is never written.
`XNU_PATCH=0 xnu-run` starts iOS unchanged.

Each changed page also needs its SHA-256 in the cache file's code signature replaced. Without that, a process that touches the page loses
its signature's validity: SpringBoard then aborted about two minutes after boot in the privacy checks ("must contain an
NSHomeKitUsageDescription key"), in both boots tried. With the hash replaced, two boots (one soaked for 6 minutes) showed no such abort.

## The "123" key and the shifted keyboard (2026-11-27)

Symptoms: "123" did nothing, and a new keyboard sat 20 points to the right until the first touch.

Cause, measured in the running app: the `UIKeyboard` view was 320 points wide and the keyboard iOS wanted to give it 360 (the panel's
width in points). `-[UIKeyboard setFrame:]` treats a change of size as a reason to reload (`activate`). Every switch of the key plane asks
for the frame again, so the switch to the numbers happened, and the reload put the letters back
(`setKeyplaneName:` -> `_didChangeKeyplaneWithContext:` -> `setFrame:` -> `activate` -> ... -> `setToInitialKeyplane`).
Why the view starts 320 points wide was not traced.

Fix: one instruction, so that only a change of height reloads. Verified in Search and Safari: letters, "123", digits, "#+=", "ABC", emoji
and back, all in place. Not verified: rotation, other keyboard types, a height change.

## Stale text (2026-11-27)

Rows of lists showed other rows' text, a label showed the clock. iOS frees memory and gets the same address with other pages while the
Metal runtime still holds a GPU import of that address, and the runtime reused it. The call to that lookup in
`SweetMetal2` (a binary of the root disk, not the shared cache) becomes `mov x0, #0`. The patch is written for the plugin build on the
phone (21,603,472 bytes), which is newer than the one in the local disk image: `host/iospatches.py` says how to get such a file and its
device offsets.

## Screen brightness (2026-11-27)

The kernel's brightness service (`sweetbacklight=1`) stalls the display after a few frames, so iOS has no backlight device. Instead
`_BKSDisplayBrightnessSet`, which the Settings slider calls, branches to a routine placed in iPad-only code (`host/iosbright.py`) that
opens `/sweetbr<float bits in hex>`; the kernel prints it (`SWEET BRIGHTNESS`) and `host/initramfs/xnu-bright` sets the panel (level
squared, 4..1023). Verified: the Settings slider moved the panel from 1023 to 123 and back. Control Center disables its slider while
`BKSDisplayBrightnessIsBrightnessLevelControlAvailable` says no (it does without a backlight device); a second patch makes it say yes
(the user confirmed the slider works, patched in the running system). The panel starts at full brightness at each boot until a slider is moved.

## Finding such a fault

No debugger runs on the hosted iOS, but its code can be changed in RAM while it runs, and the kernel log reports every user crash with the
fault address.

1. Disassemble the suspect method from the shared cache (`bonito/tools/objc.py`, `dsc.py`).
2. Build `host/sweetpoke` (`make -C /usb/work/linux/out M=$PWD/host/sweetpoke ARCH=arm64 modules`) and copy the module to the phone's `/tmp`.
3. `host/iospoke.py on ADDR INSN` replaces an instruction, `off` restores it. It looks first and refuses a spot that matches many places
   (a function's first instructions do: one such patch hit 403). Code pages can be read from disk again, which drops a patch. Useful probes: `ldr xzr, [xN]` (`f940001f` for x0) crashes
   with the fault address equal to the register; `br xN` does the same for any value and shows that the place was reached. For a double,
   `fmov x9, dN` followed by `br x9` (the top byte of the address is not reported).
4. The app dies and restarts; read `sub 0x...` in the `CRASH` line (`host/klog.py` keeps only 10 minutes per run).

## accountsd waits on lockdownd for ever (2026-11-28)

Notes opened to a black screen. Process samples (boot-arg `sweetsample=MobileNotes,accountsd`): Notes' main thread in a synchronous XPC
call to `accountsd`, whose threads sat in `recvfrom` under `lockdown_copy_value` from `_tetheredSyncSourceTypeForDataType`. `lockdownd`
was still in its own start-up, in a message call that had not returned (its log ends there on every boot looked at); it is not patched.
`accountsd`'s question is whether a computer syncs this kind of data, so the function now returns at once what it returns when it cannot
ask, `@"iPhone"` (three instructions, `host/iospatches.py`). After it: Notes shows its welcome screen. Any other program that calls
lockdown would wait the same way.

## Stock apps (test copy, 2026-11-28)

32 of Apple's apps (Calculator, Clock, Notes, Calendar, Files, Weather ...) sit in `/private/var/staged_system_apps`: a real device installs
them at first boot, which this system never gets to (it boots as a restore does). `host/stores/stockapps.sh` moves them to `/Applications`
before XNU starts; tried on the copy in RAM only. Opened and showing their screens: Calculator, Clock, Calendar, Photos, Notes, Mail, TV,
Health, Reminders, Music, Settings, Weather (no data offline), Files. Blank after 30-90 s with no network: Maps, News, Podcasts, FaceTime
(why is open). Writing this into the saved changes is the user's decision.

## Widgets turned black (2026-11-28)

Widgets appeared and then faded to black. `chronod`, which keeps the widgets' pictures, had a Metal device (`mtl2-clients`) and asked it
for `MTLPixelFormatRGB8_444_2P` (surface format `_RB4`), which the metal2vulkan bridge refuses ("texture over buffer refused"). Making
those surfaces BGRA in the kernel did not help (the format is chosen before). Without a Metal device for `chronod` (tried on the test
copy with an immutable client list) the widgets are drawn, so the kernel's list no longer names `chronod` or widget extensions. Open: many
widget programs are killed at boot for taking too long to start ("extension check-in timeout").

## Zebra in "Demo Mode" (2026-11-28)

Zebra starts `/var/jb/usr/bin/id -u` as root with `posix_spawnattr_set_persona_np(99, OVERRIDE)` and installs nothing unless it answers
`0`. The kernel returned `ESRCH` for a persona that does not exist, and nothing here creates persona 99 (inferred from the source and the
missing `exec id`). The hosted kernel now applies the override uid/gid alone in that case; the `com.apple.private.persona-mgmt`
entitlement is still required.

Checked on a throwaway copy (kernel CI run 46178857066): the log shows `SWEET persona 99 missing: pid N runs as uid 0`, then `exec id`,
and Zebra's home screen no longer shows Demo Mode. Installing a package was not tried (that copy has no internet).

The first version changed the child's uid without moving it between the per-uid process counts, which `exit` decrements: after some root
commands the saved system panicked with `chgproccnt: lost user` (kern_proc.c). The counts are now moved as `setresuid` does.

Fixed kernel (CI run 46182579217), test copy: `bonito/userland/persona-stress`, run as `mobile` by a LaunchDaemon, started 600 root
children this way; all ran as root, no panic. An earlier run with a first version of the program logged only 503 spawns and no verdict
(cause unknown). The program was not run against the faulty kernel.

## The patcher put neighbouring instructions in the wrong places (fixed 2026-11-29)

`host/iospatch.c` looked a patch up only after writing the ones before it. The bytes that identify a patch include its neighbours, so of
the three-instruction accounts patch only the first landed; the other two were found "elsewhere" on the disk (offsets 0x1e42a78e8 and
0x63b2a9f4 in a phone's boot log, other code than meant) and written there, into the snapshot in RAM. All places are now looked up before
any write. Checked on this computer with a sparse stand-in of the disk (all changes where meant); not yet booted. What the two misplaced
words broke is not known.
