# Diablo III (PS4) — technical notes

Diablo III on PS4, *Reaper of Souls – Ultimate Evil Edition*: developed on the Brazilian release
CUSA00243 with its 1.47 update (Eternal Collection, client 2.7.7) and the US 1.00 (CUSA00242); the
European releases (CUSA00433 / CUSA00434) use the same patches, found by signature. This file covers what
the port adds on top of the shared runtime (`src/`), GPU core (`gpu/`) and launcher
(`launcher-rust/`).

## Versions

- **CUSA00243 + 1.47** (the main target): the update is a separate folder (`SANCTUARY_PATCH_DIR`) laid
  over the base game by `scripts/game_update.py`. Its eboot needs the game's own PSN toolkit
  (`libSceNpToolkit2.prx`, linked from the update's `sce_module`), POSIX
  semaphores (`src/runtime_sema.c`), `pthread_mutex_timedlock` and a few more offline answers.
- **CUSA00242 1.00**: the first target; everything above works on it too.

Add-ons: the Brazilian release's add-on PKGs carry US content ids, so they install under
`addcont/CUSA00242`; `run.py` looks there for either title. 1.47 lists its add-ons (and unlocks the
Necromancer, `NECROMANCER00003`) only when the system sends ENTITLEMENT_UPDATE (0x10000003) or
ADDCONTENT_INSTALL (0x10000009): its system event loop (`sceSystemServiceReceiveEvent`) creates the
add-on refresh job, which calls `sceAppContentGetAddcontInfoList` for service labels 0 and 1 and
sets one ownership bit per known label. The runtime sends one ENTITLEMENT_UPDATE once AppContent is
initialized and add-ons are installed (`src/runtime_services.c`).

Both share their saves (the game keeps them under `CUSA00242`); 1.47 upgrades a 1.00 save after
asking. Update PKGs keep the game's content type (0x1A): the installer tells them apart by
param.sfo's CATEGORY `gp` and installs them into `<TITLE_ID>-UPDATE`.

## Data folders

Settings, saves (`user/savedata/`, with `user/savedata_backups/`), logs and generated files live in
one data folder, which the launcher opens with **Advanced → Files → Port folder**:

- **Linux AppImage:** `~/.local/share/sanctuaryport`, or a `SanctuaryPort-data` folder next to the
  AppImage (portable mode). The tarball keeps everything in its own `SanctuaryPort-data`.
- **Windows:** the extracted folder, or a `SanctuaryPort-data` folder next to `SanctuaryPort.exe`
  (its first start copies the saves and settings you had).
- **RecompLauncher:** the game's `recompdata` folder, on Linux and Windows. Its first start copies the
  saves and settings of an earlier RecompLauncher install there (the old folder stays). On Linux, to
  restore an older RecompLauncher backup, copy its `savedata` folder into `recompdata/user/` by hand.
- `--data-dir DIR` wins over all of these.

## Game profile

`scripts/game_profiles.py` gives CUSA00242 its own modules (`libc.prx`, `libSceFios2.prx`) and
environment; the caller's environment always wins over the profile:

| Variable | Value | Why |
|---|---|---|
| `SANCTUARY_DEFERRED_READBACK` | `0` | the 3D hero in hero creation renders only with immediate readbacks |
| `SANCTUARY_STALE_READBACK` | `0` | same |
| `SANCTUARY_DISABLED_OPTIMIZATIONS` | `12288` | the draw-preparation workers render the world grey |
| `SANCTUARY_VSYNC` | `0` | the engine paces itself on vblank; FIFO on top capped it at ~20 FPS |

`run.py` also points `SANCTUARY_ADDCONT_DIR` at `<games folder>/addcont/CUSA00242` (the add-ons are
listed by `src/runtime_content.c`) and gives the window the game's own icon and the SDL app id
`diablo3` on Linux.

## Render resolution and upscaling

The renderer's setup (eboot 1.47, image offset 0xbb1e4) sizes everything screen-sized from
`sceKernelIsNeoMode() ? 3840x2160 : 1920x1080` into `[obj+0x4c]`/`[obj+0x50]`: the display buffers,
the scene and the quarter-size post chain follow it (the 1536x1536 shadow map does not), and
`sceVideoOutGetResolutionStatus` is only read for the refresh rate. `patches/Diablo_III.xml` has a
Resolution Patch per 16:9 size (480p to 4K) that replaces the base PS4's 1920 and 1080; the
launcher's and the in-game menu's Render resolution pick it (`SANCTUARY_ALLOWED_RESOLUTIONS`). On a
Radeon 760M: 1080p and 1440p hold 60 FPS, 4K about 44. `SANCTUARY_NEO=1` (a PS4 Pro) gives the same 4K.

Frame rate: the game paces itself. After each frame (1.47 eboot 0xbef87) it sleeps and spins until
`[obj+0xce0]` microseconds have passed since the last one; 0xbda8a sets it from
`sceVideoOutGetResolutionStatus`'s refresh rate (16683 for 59.94 Hz, 41701 for 23.98, 20000 for
50), so a faster vblank alone stays at 60. The "Frame Limiter" patches (both executables) replace
16683 with 33367 (30), 8341 (120) or 0 (200, below); the launcher's Graphics > Frame rate
(`sanctuary.ini frame_rate`, run.py) picks one, and above 60 run.py sets a 480 Hz vblank and the
present limit (`SANCTUARY_FPS_LIMIT`). 200 FPS gets 480, the vblank's own rate: without a limit
a frame waits for the next vblank tick, with one it is shown when it arrives, as at 60 and 120.
That limit is not the frame rate, so the `Stall:` lines of `SANCTUARY_FRAME_STATS=1` keep the
40 ms threshold they have without a limit (`SANCTUARY_STALL_MS` sets another). The game's clock
follows real time: the same 99 s route in the Royal Crypt gave the same `time_played` and the
same walking distance at 60, ~100 and ~114 FPS, with no audio starvation. A Radeon 760M reaches
about 85 FPS in New Tristram and 100-114 in the Royal Crypt (the port's recording thread is then
the limit).

Ultrawide: right after the size, the renderer setup stores the camera's aspect ratio, 16/9 as a
float in `[obj+0x54]` (`movl $0x3fe38e39`, imm32 at 0x4bb218). The 2560x1080, 3440x1440,
3840x1600 (21:9) and 5120x1440 (32:9) patches write width/height there too: the game widens its
view (more of the scene at the sides), keeps the hero and the HUD in proportion (globe round,
minimap at the right corner) and centres its menus. Checked at 2560x1080 (world, pause menu,
inventory). The 16:10 sizes (1280x800 for the Steam Deck, 1920x1200, 2560x1600) write it the same
way.

The scenes around the hero are loaded (models, lights, the map) within a box made for a 16:9 view, so
at 32:9 the sides showed scenes loading in only as the hero came near (GitHub #162). The always-on
"Bug Fix - Wide Screen Scene Loading" makes that box wider by the screen's width over 16:9's (2x at
32:9, about 1.34x at 21:9); nothing changes at 16:9 or 16:10. Details in the patch's comment in
`patches/Diablo_III.xml`. Seen at 5120x1440 on the road into New Tristram (lights at the right edge
loaded with the fix, missing without it); monsters and objects at the edges were not checked.

Text below 1080 lines: the game picks a font set by screen height (1.47: eboot 0x2015c1 and three
more sites, `>2159 -> 0x10, >1079 -> 8, >899 -> 0x20, >719 -> 2`, else 1 or 4 at 576; 1.00 has the
8/2/1/4 part only, 0x17b47c and three more), but the PS4 build only ships the 1080p and 2160p sets:
at 720p, 800 or 900 lines the HUD bars and icons stayed and every text (menus, tooltips, item
names) was gone, without any error (PR #15). The resolution patches under 1080 lines turn the `ja`
after `cmp $1079` into `jmp`, so the game uses its 1080p fonts and scales them like the rest of the
UI. Found by comparing frame captures: the font shaders (vs/ps f405edba/0ed7c8fb) were never drawn.
Those fonts come in fixed sizes (1080p set 12..90, 2160p set 24..180 for the main font, and only
two sizes per set for some), and the size the UI asks for is the style's size times the UI scale
(screen height / 720, `0x2f35c0`). The layout (1.47 eboot 0x202000) measures the largest size at
or below it; the draw (0x201ee0) took the first one above it, or the largest one when none is above.
At 1080 and 2160 lines the sizes match. At 800 and 900 lines text came out larger than its box: the
button labels under the action bar went past the bottom of the window at 1280x800 (GitHub #77).
Between them the 1080p set has no size large enough for some fonts: at 1440p the quest dialog
subtitles above the speakers' heads were three quarters of their 1080p size, at 1800p 60% (#75).
run.py adds two patches by render height: "Text Size - Layout Size" (every height but 1080 and
2160) rewrites the draw's loop (0x201fa3, same 43 bytes) to take the layout's size, the smallest one
when none is below; "Text Size - Both Font Sets" (above 1080, below 2160) makes the four font set
choices load mask 0x18 (both sets) where they loaded 8, so 1440p finds the 2160p sizes. Checked:
the subtitles at 1440p match 1080p (1800p: 1.2x, the size the game asks for), the labels fit at
1280x800, 1920x1200 and 2560x1600, the pause menu is unchanged. Separate patches, so an eboot
without these sites keeps its resolution patch.

Frame rate 200 FPS, the top choice (`frame_rate=0`, the value of the former Unlimited, so existing
sanctuary.ini files keep it): with the "Frame Limiter - Unlimited" patch the limiter above does not
wait, but the game then stops at about 143 FPS because it has a second limiter. Its end-of-frame
code (eboot 0x234190) calls 0x2354f0 with the PC game's "Max Foreground FPS" setting
(`MaxForegroundFPS`, `[settings+0x78]`, default 150, range 1..200) unless `LimitForegroundFPS`
(`[settings+0x74]`, default 1) is off. It sleeps 1 ms at a time until `(n + 2000) / (2 * n)` whole
milliseconds have passed since its last frame: 7 ms for 150. At 30, 60 and 120 FPS the first
limiter has waited longer and this one returns at once (stack samples on the title screen without
a wait in the first: the main render thread is in that sleep loop 95% of the time, and the game's
frame is 7.000 ms). So run.py adds "Max Foreground FPS - 200" with that patch, always and only
then: the call that reads the setting (0x2341fb) becomes `mov eax, 200`, the setting's maximum, so
the limit is 5 ms: up to 200 FPS, 191 to 196 measured on the title screen (the limiter wakes a
little after each whole millisecond; frame pacing median 5.2 ms). The value read is replaced, not
the default, because a saved preference is applied after the defaults. The log and the in-game
menu name the result "200 FPS"; `frame_rate=200` is read as 0. One signature covers every
executable checked with `scripts/patches.py`, matching once in each: 1.47 and 1.46 (write at
0x2341fb), CUSA00243's 1.25 update (0x22d27b) and the 1.00 disc executable of CUSA00434 and
CUSA00243 (0x1a56e7, where the getter reads `[settings+0x64]`); the call target and the je
distance are left open, and the limiter's arithmetic must match too. On an eboot.bin where it does
not, the entry is skipped, the game's own 150 still holds the game, and they say `about 143 FPS
(Max Foreground FPS - 200 not found in this eboot.bin)`. 200 is
as far as it goes on purpose: it is the game's own maximum, and above it cloth runs faster than
real time. What depends on the frame rate above the game's own 150, from the code (not measured
unless it says so):

| What | Where | At 200 FPS | Above 200 FPS |
|---|---|---|---|
| Cloth: its time step is the frame time, smoothed, with a floor of 5 ms | 0x37980 (solver 0x3bae0) | about real time (a frame the millisecond clock cuts short of 5 ms is stepped as 5: marginally fast) | **runs faster than real time**: 1.25 times at 250 FPS, 2.4 times at 480. This is why the cap is 200 |
| Cloth damping is applied per step, not per second | 0x3bae0 | 3.3 times the damping per second of 60 FPS (2.4 times at 143 already): stiffer cloth | more |
| Game time advances in units of 1/3000 s | frame function 0x2abc0, clock 0x54ae30 | a frame is 15 units; one unit of jitter is 7% | 8% at 240, 16% at 480; above 3000 FPS a frame's update is skipped |
| Game time is a 32-bit float of seconds, reset per game | `[clock+0x60]`, 0x277b0 | after 2 h in one game a frame's step is known to 0.5 ms (10% of a frame, 7% at 143 FPS), after 9 h to 2 ms (39%, 28% at 143) | worse in proportion |
| Two blends with a fixed factor per update | 0x2a4550 (`x += (0 - x) * 0.2`), 0x2a4380 (`x += (target - x) * 0.1`) | settle 3.3 times as fast as at 60 FPS; what they drive is not known | faster |
| Dynamic resolution works on a 60 FPS budget (GPU time over 15.25 ms lowers the scale) | 0x26e80 | cannot help hold 200 FPS; it only acts below 66 | same |
| Characters between ticks (the #24 defect) | 0x256fc0 | uneven steps without its fix, as at every rate above 60 (measured at 250 game frames per second: 0.44) | same |
| Physics steps once per frame with the frame's time | 0x3d2700 | not known | not known |
| Interface animation, input repeat, camera smoothing, audio | not read | not known | not known |
| Work: 40% more frames than at 143 FPS | | more CPU and GPU load, heat and power | without any limiter the title screen alone took 3.6 CPU cores (measured) |

Frame rate 240 FPS (GitHub #123, 240 Hz screens; `frame_rate=240`, or any free rate from 201 to
240): the Frame Limiter waits 4170 us, and run.py adds two other entries instead of "Max Foreground
FPS - 200". "Max Foreground FPS - 250" is the same write with 250: `(250 + 2000) / 500` = 4 ms, so the
second limiter lets up to 250 through and the first one sets the rate. "Cloth Time Step - 4 ms" lowers
the cloth floor of the table's first row from 5 to 4 ms, so cloth keeps real time at 240 (no frame is
shorter than the second limiter's 4 whole ms). It is in two copies, 0x37980 and 0x3a1d0, each with its
own constants (`dt < 0.005 ? 0.0005 : 0.1 * min(dt, 1/60)`); the entry points the two loads of each at
0.004 and 0.0004 of its own and leaves the game's constants alone. Its signatures tell the copies apart
by the padding before them, so it is checked for the 1.47 executable only: elsewhere it is skipped and
cloth runs 1.2 times fast at 240. The other rows hold as written, one step further (stiffer cloth,
more load).

None of these is a fault of the game's logic, which runs in 60 Hz ticks from the clock. With
V-Sync on, the game's wait for the GPU after each frame includes the display's vsync (the note on
`SANCTUARY_VSYNC` in `scripts/game_profiles.py`), so the display sets the pace and 200 can only
differ from the former Unlimited on a display faster than 143 Hz; that combination has not been
measured.

Below the window, FSR 1 (`fsr1=1`, launcher Graphics > Upscaling, in-game Image) upscales the
picture and RCAS sharpens it; a render resolution under 1080p then opens a 1080p window.

FSR 3 (`temporal_aa=fsr3` in sanctuary.ini; launcher Graphics > Temporal
anti-aliasing, in-game Image) runs on the finished frame at its copy to the display buffer:

- Camera: each scene draw's vertex constant block (2384 bytes) holds its object-to-clip matrix at
  floats 56..71 (the vertex shader unpacks the position with [448..454] and multiplies). Draws whose
  matrix is a symmetric perspective (row 3 unit, rows 0/1 orthogonal to it) are keyed by object
  (shader and position decoding; not floats 40..55, which for most draws follow the hero's light,
  so a running hero used to lose the camera on ~40% of the frames); the
  camera displacement most objects agree on between two frames (static scenery) moves the tracked
  camera (`CameraMotion::OnObjectBlock`, `ResolveObjectCamera`). Near about 1, far about 6000.
  The axes and projection come from one of the agreeing objects, which still differ by up to a
  degree or two: a different one each frame rolled the camera about half a degree back and forth,
  and a quarter of the frames got vectors 10-30 px off while walking (the "ghosting" of FSR 3).
  The same reference is kept while it agrees (`reference_key`), else the one closest in axes to
  the last camera. Measured on dumped inputs (frame k-1 warped by frame k's vectors against frame
  k, New Tristram walk): mean error 0.019 -> 0.007, worst frame 0.047 -> 0.009.
- Dynamic resolution changes the scene's viewport about twice a second under FSR 3 on a small GPU;
  each frame's vectors point into the previous frame's own viewport (`previous_rect`, `prev_size`
  in camera_motion.comp, the object vectors rescaled the same way): on a size change the error
  was 0.0196 against 0.0032 now (the same as frames without a change).
- Depth: the single-sample copy of the 2-sample scene depth the game draws after its opaque pass;
  the camera is resolved there. Geometry drawn with the scene depth is jittered (Halton). The scene depth is the last perspective draw's depth before the scene depth copy, fixed there for the next frame: the pause menu draws the hero on a pedestal with its own camera and depth at the start of the frame, and jittering part of it (its colour draws, not its depth pre-pass) made the pedestal flicker (GitHub #18).
- Window = render size: FSR 3 upscales the scene's viewport (dynamic resolution keeps it at 70-100%
  of the frame, top left) to the frame size. The result goes into an image as much larger than the
  frame as the frame is than the viewport (one per viewport size, `ViewportTarget`), with the
  frame's alpha (the display copy reads it) blitted in first, and the display copy samples that
  image instead of the frame (`RedirectSampled`, until the next draw that is not to a display
  buffer). Vectors are then viewport-relative (`RecordMotion` `same_scale`). On the 760M at 1080p
  the picture has about 12% more detail than FSR 3 on the whole frame stretched afterwards (mean
  gradient 4.35 against 3.89; the banner in New Tristram is visibly sharper), at the same 60 FPS.
  `SANCTUARY_FSR_VIEWPORT=0`: the old way (FSR on the whole frame, written back, alpha kept).
- Render size below the window: FSR 3 upscales to the window; the display copy samples the result,
  the display buffer and the HUD's own depth are redirected to window-size host images (the HUD is
  drawn at full size) and the presenter shows that buffer (`RunDisplayUpscale`).
- FSR takes no 10-bit input: a 16-bit float copy of the 10-bit frame goes in.
- Object motion: skinned draws (heroes, monsters, NPCs: the 2160-byte bone palette, see
  `Motion::ClassifyBuffer`) of the lit scene keep their clip positions across frames and write
  their own vectors into a 2-sample target resolved before FSR (`ObjectMotion`); the rest keeps
  camera vectors. About 45 draws a frame in town, no FPS cost. `object_motion=0` turns it off.
- Reactive mask (opt-in, `reactive=1`): the 2-sample scene is kept at the first additive draw
  after the depth copy (the darkness and fog layers are drawn by then) and compared with the
  scene when the next target starts (`reactive_msaa.comp`); about 5% of the pixels in town (torch
  glow, lamps, objects fading out in front of the hero). At the display copy the 2-sample scene
  already reads black (its memory is used again), so the mask cannot be taken there.
- Dynamic resolution: the game draws its scene in the top-left part of its targets and the
  display copy stretches it. The camera vectors and frame generation use the scene's viewport
  (`CameraMotion::SceneRect`). With the GPU timestamp counter in nanoseconds (PS4: 100 MHz) the
  game measured its GPU time ten times too long and stayed at its minimum, 70% (1344x756 for
  1080p), all the time; fixed in `pm4_cmds.h` (`GetGpuClock64`): full 1080p at 60 FPS on a 760M.
  The game times its frame with six end-of-pipe GPU clock writes. Written when the commands were
  recorded, they measured the recording thread (fast, then stalled on the GPU at random points):
  at 4K on a 760M the scene jumped between 70% and 95% and ran at 22-30 FPS. They are now Vulkan
  timestamps written by the GPU and copied to guest memory once it has passed them
  (`vk_guest_clock.cpp`): the scene stays at 70% there (32-38 FPS) and at 100% at 1080p (60 FPS).
  `SANCTUARY_GPU_CLOCK=record` brings back the old values. The game's floor is 70%; its post
  passes always run at the full size. Graphics > Dynamic resolution off (`sanctuary.ini
  dynamic_resolution=0`) applies the "Dynamic Resolution - Off" patch: the scaler's update (1.47
  eboot 0x26e80) has a branch of its own that stores scale 1.0, and the patch always takes it. An
  executable the patch's signature is not found in (the US 1.00 one was not examined) gets
  `SANCTUARY_DYNRES=fixed` instead, as every one did before: the GPU clock the game reads runs 64
  times slower (`guest_clock_scale.h`), so the game finds its GPU time under budget (scenes below
  100% were still recorded that way; why is not established). Set by the caller,
  `SANCTUARY_DYNRES=fixed` chooses the clock method without the patch, and any other value leaves
  dynamic resolution on.
- Frame generation (experimental, `frame_generation=1`, read at start): `vk_frame_generation.cpp`.
  Per display buffer (the guest flips on another thread, sometimes after the next frame started):
  depth (R32F copy, `depth_copy.comp`), motion vectors, and the display buffer before the HUD's
  first draw. At the flip the HUD-less copy goes through the presenter's passes, FSR 3 frame
  interpolation makes the in-between frame, and the presenter shows it half a real frame before
  the real one (needs a display of twice the frame rate). On a Radeon 760M it costs about 6 ms
  a frame, more than the 60 FPS budget has left: real frames drop to 45-53. Stats:
  `SANCTUARY_FRAME_STATS=1`; `SANCTUARY_FG_SHOT_GENERATED=1` screenshots the generated frames.
- Not done: DLSS (the path exists, untested: no NVIDIA card here).
- FSR 4 through AMD's FidelityFX SDK (PR #144, Windows only; `temporal_aa=fsr412`, or
  `fsr412_lite` for handhelds and integrated GPUs; launcher Graphics > Upscaling, in-game Image):
  the same display path as FSR 3, through AMD's FidelityFX API (`vk_fsr412.cpp`, headers from SDK
  2.4.0 in `gpu/third_party/ffx_api`). The player puts `amd_fidelityfx_loader_vk.dll` and
  `amd_fidelityfx_upscaler_vk.dll` from AMD's FidelityFX SDK release (GPUOpen) next to the game;
  they are not in the repository or the release. They are loaded from the executable's folder
  (or its `bin\`) only, or from `SANCTUARY_FFX_LOADER_VK` (a full path). The newest FSR 4 provider
  the loader lists is used (`SANCTUARY_FSR4_VERSION`: the first whose name contains this text;
  `SANCTUARY_FSR4_LITE=1`: prefer a Lite one; `SANCTUARY_FSR4_ALLOW_FSR3=1`: accept an FSR 3
  provider when there is no FSR 4 one). Without the loader or an FSR 4 provider (always on Linux,
  where AMD ships no loader) the setting turns to FSR 3.1 after one frame (`Upscaler: falling back
  to FSR 3.1` in the log, the reason in the in-game Image tab). Not tested here (no Windows + RDNA 4).
- Debug: `SANCTUARY_DEBUG_MOTION=1` (motion overlay; toggles 1<<20..23 depth / view z / reprojected
  frame / error map), `SANCTUARY_CAMERA_TRACE=1`, `SANCTUARY_CAMERA_FREEZE=1`,
  `SANCTUARY_DUMP_TRIGGER/_DIR/_FRAMES` (FSR inputs and output as raw files).
- FSR itself needed `gpu/patches/fsr-vulkan/0004` (never protected memory): on Mesa 26 RADV it
  wrote garbage without it.

The profile's `SANCTUARY_MENU_HIDE=vsync,engine_fps,readbacks` leaves out of the in-game menu what the
profile fixes or the game lacks. Development: `SANCTUARY_OPEN_MENU_AFTER=<seconds>[:<tab>]` opens the
menu in scripted runs; `SANCTUARY_CHOICE_ANSWER=<index>` answers every list drawn over the game
(save list, invitations) with that item 3 s after it opens (`-2`: cancel); `SANCTUARY_VIDEO_OUT_SIZE=WxH` changes the size `sceVideoOutGetResolutionStatus`
reports (Diablo III ignores it).

## Local co-op (up to 4 players)

`src/runtime_pad.c`: user N (2..4) owns its own SDL gamepad. A further gamepad is a candidate
until a button is pressed on it; then it takes the lowest free player after player 1 and keeps it
until it disconnects (GitHub #20: before, any device SDL listed took player 2 at once, such as a
DualSense's motion-sensor device whose axes always move, and the real second pad went to player 3).
A press that player 1's pad holds too is taken for a Steam Input mirror of player 1 and ignored. Pad handles are the user ids.
`runtime_pad_users()` returns a bitmask that the UserService (`src/runtime_services.c`) turns into
LOGIN/LOGOUT events and `sceUserServiceGetLoginUserIdList`. The game itself does the rest: the
new player presses the bottom face button and gets hero creation or selection.

### Player profiles (GitHub #93, #86)

`src/runtime_profiles.c`: a profile is a named save folder, `<user>/savedata/<id>/`, listed in
`<user>/profiles.txt` as `id<TAB>name` lines (ids are numbers; at most 64 profiles). The launcher
(Game > Players, `launcher-rust/src/core/profiles.rs`) and the runtime both read the list, and both
make it the first time from the saves already there: profile 1 named after the old Player name
(`SANCTUARY_PLAYER_NAME`), and each other numbered save folder as "Player N". So the saves of users
1..4 from before profiles are profiles 1..4, unmoved.

The game's users 1..4 are seats, taken in the order controllers press a button. The launcher
remembers every controller it has seen (setting `pad_profiles`) with the profile it plays, and
passes them as `SANCTUARY_PAD_PROFILES`: one `profile<TAB>guid<TAB>serial<TAB>path` line per
controller with a profile (the keyboard's guid is `keyboard`). A controller is known again by its
serial (SDL's, from HIDAPI or evdev), else by its device path when either has no serial, else by
its model (guid) when it is the only one of that model listed; two identical controllers without
serials may be taken for each other, which the launcher says.

- Seat 1 has no controller until one presses a button: the first controller (or the keyboard) to
  press is player 1. The game hears nothing from player 1 until it has a profile (Diablo III reads
  no save before its "Press any button").
- A controller that takes a seat plays its own profile (`runtime_profile_device`). Without one, or
  when another seat holds it, the seat is taken but not logged in: `runtime_pad_users()` leaves it
  out until the player chooses a profile (or makes one, named with the keyboard; Cross accepts
  "Player N") from a list only that controller and the keyboard answer. The other players keep
  playing. Circle gives the seat back. A game dialog (save list, name box) takes the overlay first
  and the list comes back after it. The seat is free again once its controller disconnects.
  With a single profile, free, the seat takes it without a list (a lone player is not asked).

Without `SANCTUARY_PAD_PROFILES` (`run.sh`, scripted runs) seat n is folder n, and player 1 is the
first controller SDL lists, as before profiles.
`sceUserServiceGetUserName` gives the profile's name. Trophies stay shared by all profiles.

### Gamepads in the background

SDL drops gamepad events while no window of the process has the focus, so a controller stops
playing as soon as another window is clicked. `pad_background=1` in sanctuary.ini (launcher
Controls > Gamepad, in-game menu Game > Controller; `SANCTUARY_PAD_BACKGROUND=1`) sets
`SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS` before the gamepad subsystem starts
(`gpu/shim/window.cpp`), and again from the window thread when the menu changes it. Keyboard and
mouse still follow the focus: SDL clears their state when the window loses it.

## FXAA

`fxaa=1` in sanctuary.ini (launcher Graphics > Anti-aliasing, in-game menu Image) runs
`host_shaders/fxaa.comp` (`renderer_vulkan/vk_fxaa.cpp`) on the finished frame at the display
copy, where FSR 3 would run: Diablo III's A2B10G10R10 frame before the HUD, so the HUD stays sharp.
Two compute passes (frame to an RGBA16F copy with the filter, then back keeping the frame's alpha);
off while FSR 3 is on. Frames in another format (menus) are left alone.

## MSAA samples

The game asks for MSAA level 4 in both PS4 modes (display-mode description, eboot 0xbe420 and
0xbe4fe). Its render-target set-up (0xbf300) makes that 4 coverage samples with 2 colour and 2
depth fragments (EQAA); the GPU core keeps the fragments, so the scene has 2 samples. The game then
copies the scene for its post passes ("PostFX Upscale", also the distortion copy) with one texel
fetch of sample 0, so the second sample never reaches the picture. The PC version resolves the same
targets with `ResolveSubresource`.

`msaa` in sanctuary.ini (launcher Graphics > MSAA samples; empty by default, the game's own) picks:

- `2`: the game's 2 samples; `4`: patch "Game MSAA - 4x" (level 16: 4 colour and depth
  fragments). run.py adds the patch; another executable skips it and keeps 2 samples. These are
  the PC version's 2X and 4X; its 8X is 4 samples at the driver's highest quality level.
- With any of them run.py sets `SANCTUARY_MSAA_RESOLVE=1`: a multisampled colour image a shader
  samples is read from a copy whose samples all hold their mean (`TextureCache::MsaaAverage`, once
  per pass). Depth keeps its samples: the SSAO, the depth copy and GTAO read sample 0 of it.
- With `SANCTUARY_NO_MSAA` (the default on AMD's and Intel's Windows drivers) the images are
  single-sampled and the choice changes nothing.

There is no "Q" mode (more coverage samples than colour samples, AMD EQAA or NVIDIA CSAA):
Vulkan has no portable way to resolve with coverage samples.

## GTAO

`gtao=low` or `gtao=high` in sanctuary.ini (`SANCTUARY_GTAO=off|low|high`, launcher Graphics >
Ambient occlusion, in-game menu Image; off by default) uses a compute pipeline
(`host_shaders/gtao_*.comp`, `renderer_vulkan/vk_gtao.cpp`: depth pyramid prefilter,
visibility-bitmask GTAO evaluation, plane-aware a-trous denoise, and full-edge store) right
after Diablo III's SSAO upscale draw writes the full-size R8 visibility target. Low uses three
slices with five staggered samples per side and applies 90% of the computed occlusion. High
uses five slices with eight samples per side and applies 85% of the computed occlusion.
Both presets use the full scene resolution and a 5×5 denoiser. The pass is matched structurally by
attachments and sampled inputs (no hardcoded shader hashes) and takes the projection from
`CameraMotion::OnObjectBlock`; the stock SSAO draw completes first and is kept untouched whenever
any input, viewport, projection, or device limit does not match.

Both presets start checking depth history after twelve consecutive evaluations with a compatible
preset, projection, and sample count. The first cache evaluation builds fresh history. Later
evaluations can reuse visibility and denoising where every contributing depth sample matches.
The cache requires the active scene to cover the entire AO target. At sizes that are not multiples
of 16 (1920×1080) the depth pyramid's texels can come from the neighboring 16×16 tile, so a
changed tile invalidates one more ring of tiles. GTAO evaluates all pixels for partial viewports
and when the device or a history allocation cannot support caching.

The store pass writes GTAO visibility straight to the stock SSAO output without applying Diablo
III's 64x64 screen-edge vignette mask: `gtao_evaluate.comp` stops rays at the viewport edges rather
than clamping depth, so it does not create the border halos the stock SSAO mask hid, and edge
normals/slopes in the evaluate and denoise passes use inward differences on the 1-px border.
Ambient occlusion off keeps the game's SSAO with its own fade.

## PC render target sizes

The PS4 build gives some render targets fixed sizes where the PC 2.8 client derives them from its
settings or the screen. `pc_render_targets=1` in sanctuary.ini (launcher Graphics > More options >
Sharper shadows and reflections; off by default, applied at start) makes `run.py` add the
"PC Render Targets" patches of `patches/Diablo_III.xml`, each found by its signature. They raise a
size to the PC's where the PC's is larger and never set one below the console's own:

- Shadow map 2048x2048 instead of 1536x1536 (1.47 eboot `0x128124`; 1.00 `0xcd851`): the shadow
  setup picks 1536 when the platform query returns 4, always on PS4, while its shader is already
  given 2048 at the highest `ShadowQuality`; the PC uses 2048 there.
- `WaterSimRT` and `InteractiveFogRT` (1.47 `0x128251`, `0x128306`; 1.00 `0xcdaad`, `0xcdb00`; one
  entry, so an eboot.bin with only one of the two signatures keeps both at 1408) and `PMA RT`
  (1.47 `0xf74a1`, absent in 1.00) at 2048 instead of 1408 and 1728, above 1280 pixels wide. The PC
  creates water and fog at 1024, or 2048 above that width. For `PMA RT` it starts from the same two
  sizes, doubles them when its hardware class is above 4 and the setting at offset 4 is 0, and caps
  the result at 2048 unless a renderer capability bit is set; what sets that bit, and the hardware
  class of a current PC at its highest settings, was not established, so the entry writes 2048 and
  only above 1280 pixels wide. Up to that width the console's sizes stay.
- Reflection colour and depth (`0xf6fc6`, `0xf750d`) at half the render size instead of 800x450,
  where that half is at least 800x450 and larger in one dimension (1080p and up, 1920x1200,
  2560x1600 and the ultrawide sizes); 480p, 720p, 900p and 1280x800 keep 800x450. On a PS4 Pro
  (`SANCTUARY_NEO=1`) the game renders 3840x2160 whatever render resolution is chosen (the
  resolution patches replace only the base PS4's size), so the option counts 3840x2160 there. The
  1.00 disc executable (`0x97060`) already creates reflections at half the render size, so the
  reflection and PMA entries are skipped there.

Each part is its own patch; one whose signature is not found in an `eboot.bin` is skipped alone and
named in the log while the game keeps that target's console size. A render resolution without a
Diablo III resolution patch keeps the 800x450 reflection when no matching entry exists.

## Local co-op full effects

When a second local player joins, the PS4 build sets a low-effects field of its graphics settings
(offset `0x60`, setter `0x2097f0`, getter `0x2097e0`) to 1 (`0x8ca80`), and clears it when one
player is left (`0x91f80`). Both the effect filter (`0x4017c0`) and `0x401870` skip entries flagged
`0x400` and take those flagged `0x1000` while it is set. `coop_full_effects=1` in sanctuary.ini
(launcher Graphics > More options > Full effects in local co-op; off by default, applied at start) makes
`run.py` add `Local Co-op Full Effects`, which writes 0 instead of 1 at that store (1.47/1.46
`0x8cae9`, 1.25 `0x8b0e9`), keeping the one-player effects (at a possible FPS cost with several
players). Skipped on 1.00.

## PC camera zoom

The PS4 archives ship both the console and PC `Observer` definitions (`ClientCommon.cpk` /
`Patch2_6_0.cpk`), and `GlobalSNO` already maps both sets:

- Default gameplay observer: `consoleObserver.obs` (FOV 35°, distance 80.01, pitch 38.21°) vs PC
  `observer.obs` (FOV 35°, distance 98.00, pitch 42.21°).
- Retro (The Darkening of Tristram): `consoleObserverRetro.obs` (FOV 10°, distance 280.00, pitch
  38.21°) vs PC `observerRetro.obs` (FOV 10°, distance 350.00, pitch 42.21°).
- Wide / zoomed-out scenes and local co-op spread: `console_wide.obs` (distance 98.00, pitch
  42.21°) vs PC `wide.obs` (distance 129.00, pitch 45.00°).

`pc_camera_zoom=1` in sanctuary.ini (launcher Graphics > More options > PC camera zoom; off by default,
applied at start) makes `run.py` add `PC Camera Zoom`.

In 1.47/1.46 it is a view dolly, after d3hack's `ViewDolly`: the game's own camera is left as it is
(the console observers, their follow, teleports) and only its eye is moved back along the view
direction where the camera builds its view matrix. `LookAt` (`0x234990`: rdi the matrix, rsi the eye,
rdx the view direction, rcx up, r8d 0 = negate the direction; this caller passes 1) has one caller, the camera update
(`0x1eeb0b`, eye = camera+0x18). `camdolly`, a code cave (`<Cave Name="camdolly" Size="184"/>`, placed in the code segment's zero
padding at start like the other caves; its constants at +160), runs first: when the
direction is the gameplay camera's (|x| = |y| within 0.03, |x| 0.45-0.70, |z| 0.45-0.75; menus,
portraits and the trigger zoom look elsewhere) it adds |direction| x 18 to the eye (the camera always
sits at +x, +y, +z from what it looks at), about the PC version's 98 for the console's 80.

Pointing the game at the PC observers instead (the first version, still the one for 1.25 and 1.00:
the `GlobalSNOGet` slot immediates in `CameraManagerGetDefaultObserver`, `CameraManagerResetCamera`
and `LeftTriggerZoomComponent::Update` switched to the PC slots, `0x3fb`, `0x3fd`, `0x400` in 1.25;
`0x37c`, `0x37f` in 1.00) also brings the PC observers' follow settings, which the console camera
code does not expect: the view trails the hero, and a teleport leaves it behind for a moment.

## Quit in the main menu (GitHub #129)

The patch *Quit Game in Main Menu* (on by default; one Metadata for 1.47, one for 1.00) puts a **Quit** entry in the main menu, below *More*.
It reuses what the PS4 demo build left in the eboot:

- The menu item list has 28 entries (label switch at `0x2ff350`, visibility switch at `0x2ff520`,
  selection switch at `0x30572c`). Entry 22 is the demo's *Quit Demo*, hidden in the full game. The
  patch hides entry 20, *Import Save* (it needs PlayStation Network and warns that it erases every
  hero), and gives entry 22 Import Save's visibility case, changed from "menu 1" (More) to "menu 0"
  (the main menu): one byte at `0x2ff6c1`.
- Its label becomes `ConsolePause:Quit` (the pause menu's "Quit", translated in every language)
  instead of `ConsoleDemo:QuitDemo`.
- Selecting it opens the game's own `H2OLayout:QuitConfirm` dialog (`0x302cf0`). Its accept callback
  (`0x3082e0`) posted the demo's event `0x1d`, which faults in the full game. It now calls the game's
  own `exit` import with status `0x5155`. The runtime's `exit` (`src/runtime.c`, `RUNTIME_QUIT_STATUS`)
  turns that status into the port's safe quit: it waits up to 30 s for an autosave in progress, then
  writes the run report and closes. The jump goes to exit's PLT entry, found from the `exit` call
  that ends `_start` (Target `exitstub`), so no GOT address is written into the patch.
- 1.00 has the same pieces with 19 entries: *Import Save* is 14 and *Quit Demo* 16 (label switch at
  `0x251c42`, visibility switch at `0x251dee` with its table at `0x251f40`, selection switch at
  `0x255b9d`). Entry 14 is sent to the case that returns 0 (hidden), entry 16 to the end of the
  default case, `cmp eax, ebx; sete al` with eax still 0, which shows it in menu 0. The dialog is
  built at `0x253fe0`; its accept callback (`0xca43f0`) posted event `0x14` and gets the same exit call.
- Builds between 1.00 and 1.47 have neither layout's signatures unless they match one of them; there
  the patch is left out and the menu stays as it was.

## A New Dawn after Act IV (GitHub #108)

Killing Diablo asks for cinematic 400, Act V's *The Shadow of Death* (the message handler at
`0x25ff82` calls play, `0xabb10`, with id 400), and never for Act IV's outro, `Cinematic_5_Outro.ogv`
(*A New Dawn*), which only the Cinematics menu plays (`0x157250`; the outro name comes from
`0xab770`: Act IV -> `Cinematic_5_Outro`, Act V -> each class's ending). The patch *A New Dawn after
Act IV* (off by default) sends that call to a cave: for id 400 while the current act (`0x54eda0`, act x
100) is still 300, it plays the outro (`0xac1c0`, not RoS) with an end callback that then plays 400 as
the game would have. Starting Act V from the menu is already Act V and is left alone; the new hero's
Act V intro goes through `0x309767`, not this call. 1.00: play `0x723a0` called at `0x1cda9b`, act
`0x429d60`, outro `0x72a20`. With the patch on, both builds enter and play games normally and other
cinematics pass through the cave unchanged; the Diablo fight itself has not been played with it.

## Button icons (Xbox, keyboard & mouse)

The PS4 game ships Blizzard's Xbox One art unused in `CPKs/ClientCommon.cpk`: the button atlas
`Textures\2DUIFontIcons_XB1.tex` (1024x256 BC3; the PS4 one is `2DUIFontIcons_PS4.tex`, 256x1024)
and the controls-screen picture `2DUIConsoleController_XB1.tex`. With Xbox icons on, `run.py`
reads them from the player's own dump (`scripts/d3_cpk.py`, a read-only reader of Blizzard's console
archive format, after github.com/RedMadKnight/D3CPKUnpack) and `scripts/d3_glyphs.py` turns them
into glyph files in the data folder's `out/glyphs/` (cached until the archive changes): each
PlayStation icon's cell of the PS4 atlas gets the matching Xbox One icon's BC3 blocks, and the
in-world prompt gets the big A scaled to 48x48. Nothing of the game ships with the port. Archive
textures are in the GPU's tiled order: 8x8 elements per tile, Morton order inside (x in the low
bit), tiles row by row. The controller picture of the controls screen is replaced too (`SANCTUARY_GLYPH_CONTROLLER=0`
keeps the PS4 one). The screen's labels stay where the PS4 pad has its buttons, so on the Xbox One
picture "Move" pointed at the d-pad and "Town Portal" at the left stick: `redraw_arrows` decodes
that corner, takes the two arrows out (clean texels copied from beside them, the stick's rings
redrawn under the old head), draws Move's arrow up into the stick and Town Portal's over it and down
to the d-pad, and re-encodes only the changed blocks (a small BC3 encoder: Pillow is not on every
player's Python). Without the archive (or if reading it
fails) the port's own drawings below are used. `SANCTUARY_GLYPH_SOURCE=port` forces them.

The game's PlayStation button glyphs live in one 256x1024 BC3 texture with one mip (XXH3 of
its guest bytes: `4df903de2d316686`), except the prompt drawn under the name of a person or object
one can use (the cross in a grey ring): a 48x48 A1R5G5B5 texture of its own (`e7edff6330b78f1f`),
loaded the first time a prompt shows (GitHub #11). `tools/brand/make_d3_glyphs.py` draws 21 Xbox cells from
scratch (no game pixels) into `assets/glyphs/d3_xbox.spg`, and the whole prompt (an A) into
`assets/glyphs/d3_xbox_prompt.spg`. When `SANCTUARY_GLYPH_ATLAS` names those files (separated by `;`), `TextureCache::PatchGlyphs` (`gpu/shadps4/video_core/texture_cache/texture_cache.cpp`)
uploads their cells over the matching texture after each upload of it; the rest of the
texture stays the game's. `run.py` sets the variable for `SANCTUARY_GLYPH_STYLE=xbox`, or `auto` with an
Xbox-style gamepad (`sanctuary-probe --gamepad`).

`.spg` format (little-endian): `"SPG1"` (or `"SPG2"`, whose guest check is the zlib CRC32 of the
guest bytes instead of their XXH3), u32 width, height, `vk::Format`, u64 guest hash (0: any
texture of that size and format), u32 cell count; per cell u32 mip, x, y, w, h (texels) followed by
its data row by row: BC blocks for a block-compressed format (sizes multiples of 4), texels for a
16 or 32-bit format.

The atlas was found with the frame capture: `SANCTUARY_CAPTURE_DISPLAY_PASSES=8` lists the UI passes,
and `SANCTUARY_DIAG_IMAGES=1 SANCTUARY_CAPTURE_PS=<pixel shader hash>` dumps the textures a shader samples.

**Keyboard & mouse keys** (`glyph_style = keyboard`, GitHub #114): `scripts/d3_keys.py` draws a keycap
with the label of the key each PS4 button is on (the runtime's defaults in `src/runtime_pad.c` plus
the launcher's changes, `SANCTUARY_KEY_MAP`), and a small mouse for mouse buttons, into the same cells
of the PS4 atlas and over the in-world prompt, as `.spg` files keyed by the CRC32 of the two textures. Everything is drawn from scratch with the port's own 5x7 pixel font; a changed key shows
from the next start.

## PKG installer

`launcher-rust/src/core/pkg_install.rs` installs fake PKGs in pure Rust: it reads the PKG header
and entries, derives the PFS keys from the content id (EKPFS from the zero passcode), decrypts the
AES-XTS PFS image, inflates PFSC-compressed files and writes the tree plus `sce_sys`. Add-ons whose
PFS is not encrypted with the zero passcode are installed as entitlement folders (Diablo's four
cosmetic packs only need the entitlement). The full game installs in about 150 s.

Older third-party extractors running on .NET 6+ silently corrupt PFSC sectors (a single partial
`DeflateStream.Read`); a dump made that way fails to load its SNO packs. `tools/pfsc_extract.py`
re-extracts an outer PFS image correctly and can `--verify` an existing extraction.

## Languages

The game shows the language packs it finds in `CPKs/`: the Brazilian release ships `ptBR_` and
`esMX_`, the US one `enUS_`, `frFR_` and `esMX_`. `run.py` (`d3_language`) replaces a system
language (`SANCTUARY_LANGUAGE`: 1 English, 2 French, 17 Portuguese – Brazil, 20 Spanish – Latin
America) whose pack is missing with the first one the dump has, Portuguese first.

## Debugging

| Variable | Effect |
|---|---|
| `SANCTUARY_FILE_TRACE=1` | log every guest open / stat / read / pread |
| `SANCTUARY_NET_TRACE=1` | with `SANCTUARY_LAN=1`: log every socket call and the first 400 packets (`Net:`) |
| `SANCTUARY_TRACE_CALLS=0xA,0xB` | log calls of guest functions that start with `push %rbp` (eboot image offsets) |
| `SANCTUARY_TRACE_POINTS=0xA,0xB` | log registers at any guest instruction |
| `SANCTUARY_TRACE_LIMIT=N` | hits logged per call/point (default 12) |
| `SANCTUARY_TRACE_DUMP=1` | with `TRACE_CALLS`: also print r8/r9 and 24 bytes at rcx |
| `SANCTUARY_FAULT_WAIT=1` | on a guest fault, stop and print a `gdb -p PID` line |
| `SANCTUARY_LAUNCH_PREFIX="gdb --args"` | start the loader under a wrapper |
| `SANCTUARY_IME_TEXT=Name` | answer the name dialog without typing |
| `SANCTUARY_PROFILE_CHOICE=1` / `new:Name` | answer a player's profile list without showing it: an item's number, or a new profile (with `SANCTUARY_PAD_FILE`, a scripted press also counts as player 1's first press) |
| `SANCTUARY_PAD_FILE=<file>` | scripted input (button names, `lx=`..`ry=`, `shot`, `p2`/`p3`/`p4` for other players) |
| `SANCTUARY_VIRTUAL_PAD=1` | attach an SDL virtual gamepad (scripted runs that need a connected controller) |
| `SANCTUARY_PRESENT_QUEUE=1` | present frames on a second graphics queue when the GPU has one (NVIDIA): a V-Sync wait no longer holds up the game's own GPU work (GitHub #103; off by default until tested) |
| `SANCTUARY_ACQUIRE_FENCE=0` / `=1` | the present thread waits on the CPU for the next screen image before the GPU waits on it (GitHub #103; AMD's Windows driver crashed without it, GitHub #110); with V-Sync off the image is acquired right after the previous present, so that wait has a whole frame to finish (GitHub #106). `1`: acquire when the frame is ready, also with V-Sync off (0.7.5); `0`: no CPU wait, as in 0.7.4 (diagnosis only: not safe on AMD Windows) |
| `SANCTUARY_DEBUGGABLE=1` | let other processes read the game's memory (`/proc/PID/mem`, gdb without root) |
| `SANCTUARY_RECORD_THREADS=1` | report (with a backtrace) any use of the Vulkan command recording from a thread that does not own it at that moment |
| `SANCTUARY_GTAO_TRACE=1` | log GTAO match/fallback state on Diablo III's full-size R8 SSAO upscale pass |

The guest image base is `0x800000000`; shadPS4 loads at `0x400000`, so its addresses are image
offsets + `0x400000`.

`tools/d3drive.sh LOG SCRIPT` plays a timed button script and takes screenshots: lines are
`<seconds> <tokens...>`, `-` releases everything, `end` stops the game. Cross at 10, 22, 34 and 46 s
reaches the world in about a minute with a saved hero. The main menu takes input about 10 s after
'press any button' (it is still loading); earlier presses are lost.

## Reverse-engineering helpers (`tools/re/`)

They read `text.asm` / `text.bin` from the current directory; `plt.py`, `vt.py` and `relo.py`
take the folder with `link_libc.py` (this repository's `scripts/`) as their first argument and read
the eboot from `D3_EBOOT` (default `eboot.bin`).

```bash
dd if=eboot.bin of=text.bin bs=1M iflag=skip_bytes,count_bytes skip=$((0x9010)) count=$((0x110778c))
objdump -D -b binary -m i386:x86-64 text.bin > text.asm
python3 -I tools/re/fstart.py 657db0          # function start + direct callers
python3 -I tools/re/strs.py 653db0 654e20     # calls and string references in a range
python3 -I tools/re/plt.py scripts eboot.bin d585d0   # PLT slot -> import
D3_EBOOT=eboot.bin python3 -I tools/re/vt.py scripts 116e1f0   # vtable slots
```

`tools/re/niddb.json` maps PS4 NIDs to names (`tools/add_import_names.py` uses it).

## LAN multiplayer (experimental, `SANCTUARY_LAN=1`)

In the launcher: Game > Player > **LAN play (experimental)** (off by default). It sends `SANCTUARY_LAN=1`, or
`0` when off, so an inherited value never turns it on.

The game has its own **LAN Play** network mode (main menu → R3 *Network Settings*), with no PSN
involved. By default the runtime reports the network cable as unplugged, so the game answers
"You have no network connection". With `SANCTUARY_LAN=1`, `src/runtime_net.c` gives it a wired
connection:

- **NetCtl** is connected and reports this machine's LAN IPv4 address. `SANCTUARY_LAN_IP` picks
  the address; by default it is the first non-loopback IPv4.
- **`libSceNet`** sockets are host sockets, with FreeBSD numbers and the `sockaddr_in` layout
  translated. Sony's `SO_NBIO` (0x1200) maps to `O_NONBLOCK` / `FIONBIO`.
- **Epoll** is host epoll on Linux. On Windows it is `WSAPoll` over the sockets each epoll holds.
- **Winsock differences are handled:** `WSAExxx` errors map to their BSD numbers, a non-blocking
  connect reports `EINPROGRESS`, `MSG_DONTWAIT` is emulated, UDP "connection reset" is turned off
  (`SIO_UDP_CONNRESET`), and the LAN address comes from a UDP connect, which sends nothing.
- **What stays off:**
  - Hostname lookups, HTTP and PSN keep failing, so nothing contacts Sony or Blizzard.
  - **Only local destinations are reachable.** A send or connect goes through only to loopback,
    10/8, 172.16/12, 192.168/16, 169.254/16, 100.64/10 (VPNs such as Tailscale or ZeroTier's
    CGNAT range) or a broadcast. Anything else is refused with `ENETUNREACH` and logged
    (`Net: ... refused`), so even a hard-coded internet address cannot be reached. The first
    contact with each new address is always logged (`Net: new destination`).
  - **The same rule applies to incoming connections:** `accept()` closes a connection from a
    non-local address and reports `ECONNABORTED`. `tests/test_net.c` checks the address rule
    (including the edge of each range), the refused `sendto`/`connect` and a local `accept`.
  - UPnP (SSDP, port 1900) is refused. The game would otherwise ask the router for a port
    forward, and LAN play does not need one.

Checked with `strace -f -e trace=%network` over a whole run on a real LAN address (menu, Find
Game, hosting in town). The game's internet sockets were UDP only (no TCP, no IPv6), and their
only destinations were the discovery broadcast and the LAN address itself.

What the game does (1.47, observed):

| Port | Use |
|---|---|
| UDP 3074 | game traffic: handshake, hero upload, world state, a 32-byte heartbeat |
| UDP 1200 | LAN discovery: *Find Game* broadcasts a 14-byte probe to `255.255.255.255:1200`; each host answers with a ~150-byte game description (host, level, difficulty, quest, party size) |

Verified flow:

1. The host picks LAN Play and plays (Continue).
2. The other player picks LAN Play, then *Find Game*. The host's game is listed; Accept joins its
   party.
3. *Join Game* loads into the host's world. Both players see each other (P1/P2).

Testing on one machine: give each instance its own loopback address and data folder. Sockets
bind to that address, and broadcasts go to `127.0.0.2`–`127.0.0.9`:

    SANCTUARY_LAN=1 SANCTUARY_LAN_IP=127.0.0.2 SANCTUARY_DATA_DIR=dataA bash run.sh   # host
    SANCTUARY_LAN=1 SANCTUARY_LAN_IP=127.0.0.3 SANCTUARY_DATA_DIR=dataB SANCTUARY_PLAYER_NAME=Player2 bash run.sh

Tested, each time reaching the host's world:

- **One machine, two instances** (loopback addresses as above): Linux ↔ Linux, Linux ↔ Windows
  and Windows ↔ Windows (the Windows build under Wine), seasonal heroes included.
- **One machine, four instances** (a full party: one host, three clients, `127.0.0.2`–`.5`).
  Every player exchanges game traffic with every other one, not only with the host, so with more
  than two machines each one must accept UDP 3074 from all the others.
- **A real PS4 on the same LAN** (CUSA00242 + 01.47): the PC joined the PS4's game and the PS4
  joined the PC's. The port puts the console's own packets on the wire, so the two interoperate.
- **Native Windows** (the same PC, dual-booted): the Windows build's own Winsock path, not only
  Wine.

Playing with a real PS4: both sides need the same game update, and non-seasonal heroes, because
offline seasons are a patch of the port that the PS4 does not have. The port's other gameplay
patches (the cheats) are best left off too.

Between machines, each one's firewall must let in UDP 1200 (discovery) and 3074 (the game).

The log stays short (`Net:`): the LAN address, refused addresses, the first contact with each
destination, failed binds, and anything the game asks for that cannot be answered. To follow a
join that fails, `SANCTUARY_NET_TRACE=1` also logs every socket call and the first 400 packets.

## Online play on a private server (experimental, `SANCTUARY_ONLINE=1`)

With `SANCTUARY_ONLINE_SERVER=<host>` and `SANCTUARY_ONLINE_NAME=<name>` the game signs in to a private
PSN master and Demonware server ([SanctuaryServer](https://github.com/liamwilliams93/SanctuaryServer),
by liamwilliams93; not part of this repository. A Windows build with a launcher that sets up the
network and firewall is [SanctuaryServerWindows](https://github.com/Pudricion/SanctuaryServerWindows),
by Pudricion, played with 0.7.9 between two PCs) and runs its own matchmaking and co-op. In the launcher: Game > Players > Online play on
a private server (experimental), with the server and the online name below it; the launcher sends
the three variables, and the two fields only while the switch is on. `src/runtime_online.c` answers the 30 PSN,
HTTP and resolver calls the game was traced making; sockets are `runtime_net.c`'s.

- CUSA00242 and CUSA00243, 01.46 and 01.47; the code patched in memory is checked by hash (CUSA00243
  01.47 has the same bytes as CUSA00242 01.47). Only 01.47 has been played. 1.00 is not supported: it
  has no `X-Signature` title-auth check for the server's answer to replace.
- Without a sign-in at start, the game stays offline.
- Only player 1 signs in to the server. Local co-op players 2 to 4 are not signed in: they play in
  player 1's game as local players, as in LAN play, and the game asks them to sign in to PSN for
  account features such as the mailbox.
- Signed in, no profile name is given to the game: player 1 is the online name, and players 2 to 4
  are that name with their seat, `Name-2` to `Name-4` (shortened to 16 characters). The keyboard
  dialog starts with the same name.
- The server knows players by name alone: anyone may sign in with a name nobody is using at the
  moment, and gets that name's account. Only for servers among people who trust each other.
- Signed in, the LAN mode's address limit does not apply: the server and other players may be anywhere.
  No host name is looked up except the server's, and UPnP stays refused.
- Invitations: the pause menu's *Invite friends...* lists the friends connected to the server over
  the game; the friend gets *Invitation from <name>* (Join their game / Decline), and joining hands
  the game the same SESSION_INVITATION event a PS4 sends. The host must be unpaused for the friend
  to enter. Other push events are not read: a friend's new game shows after the next start. No TLS.
- Two instances on one machine (testing): give each its own `SANCTUARY_LAN_IP` (127.0.0.2,
  127.0.0.3), as for LAN play; with the same address both bind port 3074 and joining fails.
- Server ports: TCP 31313, 31315, 31316 and 3074; UDP 31317 and 31318.
