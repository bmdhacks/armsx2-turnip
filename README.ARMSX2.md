# ARMSX2 Turnip

This is Mesa, with the changes [ARMSX2](https://github.com/ARMSX2/ARMSX2) — an
ARM64 PlayStation 2 emulator — makes to **Turnip**, the open Vulkan driver for
Qualcomm Adreno GPUs (`src/freedreno/vulkan/`). Outside Turnip there are a few
smaller changes, each described below: rotated presents and a build switch in the
Wayland window-system code, compressed swapchain buffers on Android
(`src/vulkan/wsi/`), a faster dynamic-state copy in the shared Vulkan runtime
(`src/vulkan/runtime/`), the Adreno 613, 722, 845 and 850 entries in the
freedreno device table (`src/freedreno/common/`), and two gralloc fixes for newer
Qualcomm buffer handles (`src/util/u_gralloc/`).

The emulator's GS (graphics) renderer reads the render target it is drawing into,
inside the render pass, on almost every frame of many games. How a driver makes
that read coherent decides how fast those games run. The patches here make it
cheaper on Adreno 6xx without changing the picture. The changes are carried in
our own driver packs and are **not upstreamed**: they trade a coherency guarantee
for speed on the strength of measurements on the devices we own, which is the
kind of change a downstream can make and an upstream should not.

## Branches

| Branch | Base | What |
|---|---|---|
| `armsx2/main` | upstream Mesa `main` of 2026-12-03 (`ec0875f62d1`, Mesa 27.0.0-devel), rebased from time to time | The release line. Current packs are built from here. |
| `armsx2/26.1.2` | Mesa tag `mesa-26.1.2` | The older line, kept for the records that were measured on it. Mesa before 26.2 hangs on some depth/stencil draws on Adreno 6xx, so ARMSX2 turns its stencil buffer off under it, which costs speed. |

Each branch is the base plus a short series of ARMSX2 commits; `git log
mesa-26.1.2..armsx2/26.1.2` and `git log main..armsx2/main` list exactly what
changed. `main` in this
repository is the unmodified upstream mirror the fork was taken from.

On `armsx2/main` the series sits on a base that moved a lot after the previous
release: the KGSL submit and wait path was reworked (errors that used to be
reported as a plain timeout now surface as device-lost or an error), the
input-attachment lowering in `tu_shader.cc` was rewritten, and upstream dropped
`magic_regs` from the device table. The changes below were re-read against that
code, not only recompiled.

The 2026-11-16 rebase took two changes from upstream that overlap ours. Upstream
now gives the Adreno 722 two CCUs, so our A722 description no longer changes
that field. Upstream also made the autotuner take one render-pass history
reference per decision and ordered the reference drop before the reaper's check;
our cheaper per-pass bookkeeping keeps its single locked lookup and clock-free
handles, and takes upstream's memory ordering and its cleanup of old latency
timestamps.

The 2026-12-03 rebase dropped one of our commits, because upstream now does the
same thing: `tu: Point to tu_program_state instead of copying it` (`2cf3bd78b8d`)
replaces our cheaper pipeline bind. Upstream leaves the pointer null until the
first graphics bind instead of pointing it at an all-zero state, and checks for
null where a descriptor-set bind reads it. Three upstream changes overlap ours
without replacing them:

- The autotuner's render-pass history map is now held through a `unique_ptr`
  (a GCC 11 build fix). Our single locked lookup uses it the same way.
- Upstream limits the combined image/sampler descriptor preload to 16 elements
  per stage. On Adreno 6xx our commit still preloads none of them, so the limit
  applies only to Adreno 7xx.
- Upstream added the `QCTDD05884411_stencil_toggle` quirk on every Adreno 6xx
  generation: a draw tested both early and late (`EARLY_Z_LATE_Z`) on a
  D32_SFLOAT_S8_UINT attachment with the stencil test on is moved to `LATE_Z`,
  discarding or not, because two such draws that differ in the stencil test can
  hang the GPU. That covers our D32S8 discard demotion's stencil case, and it
  also moves to `LATE_Z` a depth-writing shader that our early-test change
  would test early, when the stencil test is on. Both of ours stay for the
  draws the quirk does not touch.

Upstream also brought the device-table work our 8xx rows had carried ahead of
the rebase: the Adreno 812, 825 and 831 rows, the a8xx VPC cache sizes grouped
by GMEM size, the doubled per-wave private memory on gen1 parts, and a GMEM size
recorded in every row (Turnip still uses the size the kernel reports, and warns
where the table disagrees).

## What the patches do

**Feedback-loop reads on Adreno 6xx (`tu: cheaper coherent in-pass attachment read
on a6xx`).** Stock Turnip makes a declared feedback loop (`VK_EXT_attachment_feedback_loop_layout`)
coherent in sysmem by setting `GRAS_SC_CNTL.single_prim_mode` to
`FLUSH_PER_OVERLAP_AND_OVERWRITE`. On an Adreno 650 that mode is nearly the whole
cost of the read. The patch emits the weaker `FLUSH_PER_OVERLAP` and adds an explicit
per-draw CCU colour clean, UCHE invalidate and wait-for-idle on every draw whose
state declares a feedback loop. 587 captured frames across three rounds were byte-
identical to stock Turnip with application barriers, at 2.0–2.9× the speed on the
scenes where the self-read is what the frame costs. Adreno 7xx and later are
untouched by this commit: they never emitted the prim-mode state.

**Feedback-loop reads on Adreno 7xx (`tu: flush before a declared feedback-loop
draw on a7xx`).** The a7xx half of the change above, and the reason for the
`axfl2` build tag. A draw whose state declares a feedback loop gets the flush a
colour-write-to-fragment-read barrier would have produced (CCU colour clean,
cache invalidate, wait-for-idle), so the application can drop that barrier.
Overlapping primitives inside one draw are still ordered only when the pipeline
asks for rasterization-order attachment access, as in stock a7xx.

**Cheaper dynamic-state copy (`vulkan/runtime: skip the rasterization and stencil
copy …`, `… skip more unchanged groups …`).** Turnip copies a pipeline's dynamic
graphics state into the command buffer on every pipeline bind, comparing every
member of every state. Pipelines an emulator switches between thousands of times
a frame differ in very few of them. The copy now skips a group (rasterization,
stencil, viewport scalars, discard rectangles, fragment shading rate, the
multisample scalars, the input attachment map) when its bytes are already
identical in the destination. The result is the same destination, bit for bit,
including the dirty bits.

**Autotuner default on the Adreno 610 (`tu: default the autotuner to
PREFER_SYSMEM on the Adreno 610`).** On a Snapdragon 662 a PS2 replay took
50.3 ms a frame with the default algorithm and 23.0 ms with
`TU_AUTOTUNE_ALGO=prefer_sysmem`, with identical pixels. Only the 610 changes;
`TU_AUTOTUNE_ALGO` and the drirc option still override it.

**Adreno 613 (`tu: default to double threadsize and PREFER_SYSMEM on the Adreno
613`).** The Anbernic RG 55G1's GPU, which Qualcomm's driver calls "Adreno (TM) A12".
Qualcomm's driver runs every fragment shader 128 wide on it; Turnip's table for the
608/612/613 family turned double threadsize off. The 613 gets its own entry with it
on, and the autotuner defaults to PREFER_SYSMEM as on the 610. On an RG 55G1 with
pinned clocks, 17 ARMSX2 GS dumps: GPU-inclusive time per drawn frame down 7.8% at
1x and 17.6% at 2x on average, no dump slower, every frame identical.
`FD_DEV_FEATURES=supports_double_threadsize=0` and `TU_AUTOTUNE_ALGO=bandwidth`
restore the previous behaviour.

**Adreno 722 (Snapdragon 7 Gen 4 / Dragonwing Q-7790, Retroid Pocket Duo).**
Five commits (three more, taken from Qualcomm's driver, are described after the
register restore below). Upstream's A722 table entry is Qualcomm's placeholder. Ours copies the A720, because Qualcomm's KGSL source treats the two
as one family (same SP counts, same clusters, same firmware), with two CCUs and
32-row tile alignment. The follow-up writes `RB_RBP_CNTL` and `RB_DBG_ECO_CNTL`
as 0 on the A722: upstream's magic-register cleanup stopped writing them on the
A710 and A720 (apparently unintended), and the A722 pack tested on a Duo wrote
them. The autotuner defaults to `BANDWIDTH` with the `TUNE_SMALL` flag on chip id
`0x43020100` (and `SETTLE`, described below). Measured on a Duo (17 ARMSX2 GS dumps
at 2x, GPU-inclusive time per drawn frame, three repetitions), that is faster than
`PREFER_SYSMEM` by more than 2% on 13 dumps and within 2% on the other 4 (Burnout 3,
Jak II, Jak 3, Ratchet & Clank: Up Your Arsenal), with none slower by more than 0.2%.
Mean -7.1%, median -8.2%, identical pixels on all 17. Without the cheaper autotuning
below, Burnout 3 and Jak II were 2.2% and 3.2% slower than `PREFER_SYSMEM`, because
the GS thread paid for the bookkeeping. Forcing GMEM costs +93% on Burnout 3.
`TU_AUTOTUNE_ALGO` and the drirc option replace the algorithm, and a set
`TU_AUTOTUNE_FLAGS` replaces the default flags (`TU_AUTOTUNE_FLAGS=none` leaves
none). The default was first `PREFER_SYSMEM`, chosen before any measurement because
community A722 drivers report glitched UI draws in GMEM. The replays do not draw the
app's own UI and post-processing passes, so that report was tested by playing: many
games and settings in ARMSX2 on a Duo showed no rendering problems and the same or
better speed than the system driver. On a Retroid Pocket Nova (Adreno 740) the same
play tests showed the speed of the previous driver and no artifacts. And `u_gralloc`
reads the Qualcomm UBWC flag from buffer handles that carry no `gmsm` magic, which
is reported for newer Qualcomm gralloc versions; without it the swapchain image is
laid out differently from the buffer. The commit messages say which numbers come
from other people's reports and not from a device.

**Cheaper autotuning per render pass (`tu/autotune: cut the per-render-pass
bookkeeping cost`, `… add a SETTLE flag …`, `… log per-second counts …`).** With
`TUNE_SMALL` every render pass goes through the autotuner, and on the Duo each one
cost about 1.5 µs of the emulator's GS-thread time, mostly bookkeeping for the
samples-passed measurement. On Jak II (324 passes a frame) and Burnout 3 (142) that
cost more than GMEM gained. The first commit removes clock reads, duplicate history
references and per-pass heap nodes without changing any decision. The second adds a
`SETTLE` flag, on by default on the A722 with `TUNE_SMALL`: once a pass's decision no
longer depends on the next measurement, only one instance in 32 is measured, and the
others get no result buffer, no GPU events and no read-back. The decision rule is the
same and is still made on every instance. The third logs per-second counts when
`TU_AUTOTUNE_STATS=1`. Measured on a Duo with the register restore below, on the 17
dumps above: every render pass makes the same GMEM or sysmem choice as without these
commits (checked on five dumps), the pixels are identical on all 17, and the GS-thread
loss on Jak II and Burnout 3 is gone (median GS-thread time per frame 14.2 ms against
14.6 on Jak II, 8.4 against 8.8 on Burnout 3). With `SETTLE`, 3 to 5% of the passes
are still measured each second on Jak II, Burnout 3 and Shadow of the Colossus, and 13%
on God of War II. The design and the test plan are in the ARMSX2 umbrella,
`devs/bmdhacks/campaigns/duo-gmem-2026-10-22/autotune-cpu-design.md`.

**Draw replay cost in the autotuner (`tu/autotune: add a per-GPU draw replay cost
…`, `… log every render-pass decision …`, `… add a per-draw constant …`, `… charge
the replay cost only for bins after the first`, `… replay cost constants for the
Adreno 650 and 740, and a default for other GPUs`).** Tiled (GMEM) rendering walks
a pass's whole draw stream in the binning pass and again for every bin; direct
(sysmem) rendering walks it once. The BANDWIDTH estimate compared bytes only, so a
pass of about 1,000 small draws over 10 bins looked like a small GMEM win and was a
large loss: on a Retroid Pocket Duo (Adreno 722) NASCAR's 1,032-draw pass took
3.73 ms tiled against 2.03 ms direct, and Shadow of the Colossus's 3.39 against
2.38. The GMEM side now carries
`draws * (per_draw + per_draw_bin * replayed_bins) + per_bin * replayed_bins`, in
the estimate's bytes. `replayed_bins` is the bin count minus the first bin: the
first is the one direct rendering would draw anyway, so a pass drawn as one bin
replays nothing and is charged nothing. Offline this removed every wrong-way flip
of a one-bin pass on the four GPUs measured (4 on the 610, 12 on the 722, 4 on the
650, 20 on the 740). The constants come from a table keyed on the GPU's name, per
draw and bin: 1,800 on the Adreno 722 (FD722, the Duo), 17,000 on the Adreno 650
(FD650, the Retroid Flip 2) and 72,000 on the Adreno 740 (FD740, the Retroid Pocket
Nova). The 650 and 740 values are the geometric middle of the range of constants
whose summed estimate error is within a small margin of its minimum; the 722 value
came from the first smoke test and was kept after the 20-dump run. All three were
checked on 20 GS dumps at 2x: frame time against no term 0.980 on the Duo, 0.953
on the Flip 2 (FlatOut 2 0.532, Shadow of the Colossus 0.874) and 0.949 on the Nova
(Splashdown 0.689). They were measured with the term charging every bin; charging
bins after the first was scored offline only. Any GPU with no row gets 6,000, a value no device was
measured for: scored across the four measured GPUs it is the one default that
takes the Flip 2's gains and slows no title near its frame budget on the slow
GPUs. The Adreno 610 has no row because it is forced to PREFER_SYSMEM, so the
chooser never runs there. `TU_AUTOTUNE_REPLAY_DRAW`, `TU_AUTOTUNE_REPLAY_K` and
`TU_AUTOTUNE_REPLAY_BIN` override the table and the default (`TU_AUTOTUNE_REPLAY_VERTEX`
for the vertex cost below). On the Duo those two
passes go direct (NASCAR's frame -1.7 ms of GPU time when its feedback-loop pass is
split, Shadow of the Colossus -1.06 ms on the emulator's normal road), while God of
War II's tiled 28- and 91-draw passes and every small tiled pass stay tiled.
`TU_AUTOTUNE_LOG=<file>` writes one line per render pass with the mode, the reason
if it was forced, and the estimate's terms, so the constants can be scored against
per-pass timings. Record and per-GPU calibration runbook: ARMSX2 umbrella,
`devs/bmdhacks/campaigns/duo-driver-next-2026-10-23/replay-cost/`.

**A cost for replayed vertices (`tu/autotune: let the replay cost count vertices`,
`… charge the Adreno 650 30 bytes a replayed vertex`).** The binning pass also runs
the vertex program of every draw once more, which a cost per draw does not see: a
pass of a few large draws was sent to GMEM. The replay cost adds
`vertices * per_vertex` when more than one bin is drawn. Indirect draws count no
vertices. Only the Adreno 650 has a value, 30; every other GPU has 0, as before.
On the Retroid Flip 2 it takes 10 to 11% off God of War II's GPU time at 1x (2.73
to 2.44 ms, and 2.85 to 2.56), where the pass of 113 draws and 325,000 vertices
goes direct, and changes nothing at 2x. Over 20 GS dumps the GPU time against 0 is
1.000 at 1x and 0.998 at 2x, and no dump loses more than the spread of its rounds
by more than 1%. With 17,000 per draw and bin that pass is chosen rightly at 1x
above 20 to 23.5 and wrongly at 2x above 54.8. More per draw and bin (28,000) also
gains 11% on Jak II at 1x, but sits 2% under the value at which God of War II
turns the wrong way at 2x, and Jak II is far under its frame budget. Record: ARMSX2
umbrella, `devs/bmdhacks/campaigns/vu1-hle-2026-12-25/results/round2/drivercost/`.

**Register restore after a context switch on Adreno 7xx (`tu: restore the a7xx
RB clear/buffer/CCU registers when switching back into a command buffer`).** On
an Adreno 722 the GPU switches to a higher priority context, such as Android's
compositor, in the middle of a tiled (GMEM) render pass. When it switches back,
it does not restore the register that says whether clears go to tile memory or
to memory, and the compositor left it set to memory. The rest of the pass then
clears the attachment in memory instead of the tile, and the pass comes out
with all but its last tile black or stale, which showed as flickering regions in
Burnout 3 and God of War II whenever the autotuner chose tiled rendering. Turnip
already rewrites these registers after a switch at the end of a tile, but on this
GPU that never happens, so its tile restore code never runs. The fix keeps a copy
of the three registers in memory whenever Turnip writes them, and gives the GPU a
small command list to run on every switch back that writes the copies into the
registers. It applies to all Adreno 7xx except the chips with KGSL chip id
0x43050a00 (Snapdragon G3x Gen 2, AYANEO Pocket S) and 0x07030002 (Snapdragon 8+
Gen 1 and 7+ Gen 2), which lose the device on their first job with it. The copies
are a few extra register-sized
writes per render pass, and the restore itself runs only after a switch. Measured
on a Retroid Pocket Duo with a GS dump replayed while a second, high-priority GLES
program draws: GMEM arms differed from sysmem in 6 to 58 of 80 frames per run
without the change and in none of 240 frames per arm, on each of Burnout 3 and God
of War II, with it (default autotuning and forced GMEM). Replay time per frame did
not change measurably (within 0.8% on three dumps). Only the A722 was tested for
the flicker itself.

**Adreno 722 setup from Qualcomm's own driver (`freedreno: use the Qualcomm
driver's magic register values on the Adreno 722`, `freedreno: turn the TP UBWC
flag hint off on the Adreno 722`, `tu: allocate uncached host-visible memory as
cached-coherent on the Adreno 722`).** Three changes found by capturing the command
stream and allocation calls of Qualcomm's Vulkan driver on a Retroid Pocket Duo and
comparing them with Turnip's. The A722 table now uses Qualcomm's values for five
configuration registers (`UCHE_CACHE_WAYS`, `SP_CHICKEN_BITS`, `SP_CHICKEN_BITS_2`,
`SP_UNKNOWN_AB01`, `RB_CCU_DBG_ECO_CNTL`; the A720 table differed there) and writes
the texture unit's UBWC flag hint off, as Qualcomm's Vulkan and GLES drivers do
(SurfaceFlinger composes with the GLES one). Neither changed speed or pixels. The
third is the speed change: Qualcomm allocates every object IO-coherent with a cached
CPU mapping, while Turnip allocated its main memory type write-combined, which KGSL
maps non-coherent for the GPU. On the A722 that type is now allocated cached-coherent,
what the `tu_override_uncached_as_cache_coherent` drirc option does elsewhere. The
gain comes from the application's memory (render targets, textures, buffers), not
from the driver's own buffers. Measured on the Duo with the three together against
`axfl2-005`, on 17 ARMSX2 GS dumps at 2x (GPU-inclusive time per drawn frame, three
interleaved repetitions): mean -8.6%, median -6.5%, God of War II -26.1% and -22.4%,
Black -17.0%, Metal Gear Solid 3 -12.5%, Shadow of the Colossus -6.5 to -10.4%, no dump
slower by more than 1.1% (Ratchet & Clank: Up Your Arsenal, within its noise). Final
frames were pixel-identical on all 17 dumps, default and forced GMEM, and identical to
sysmem under a second, high-priority GPU client (0 of 640 frames wrong; the unfixed
pack `axfl2-004` failed in the same session). Registers that Qualcomm's bin preamble
restores and Turnip's does not (point size, dither, flat-shading mode, stereo
rendering, private-memory bases) were checked on the GPU: the draw-state registers
are back before every draw that renders, the others do not affect what ARMSX2 draws,
so no restore was added. The replays do not draw the app's own UI or present
through SurfaceFlinger, which is where a memory-type change could still show something,
so the build was then played in ARMSX2 on a Duo: it ran well, with no rendering
problems reported. Only the Adreno 722 is affected by the first two changes. The
third also applies to the Adreno 8xx parts under KGSL (next paragraph); every other
GPU behaves as in `axfl2-005`. The record is in the ARMSX2 umbrella,
`devs/bmdhacks/campaigns/duo-driver-next-2026-10-23/stock-diff/`.

**Cached-coherent memory on Adreno 8xx (`tu: allocate uncached host-visible memory
as cached-coherent on KGSL Adreno 8xx`).** The third change above, widened from the
Adreno 722's chip id to the chip generation under KGSL: the uncached host-visible
memory type is allocated cached-coherent on the 722 and on every Adreno 8xx part
under KGSL (the 810, 812, 825, 829, 830, 831, 840, 845, 850, X2-45, X2-85 and X2-90
entries of the device table),
wherever the kernel reports cached-coherent memory. The 8xx parts under msm and
virtio keep the uncached type, because exported and shared buffers are allocated
through it there and nothing has measured that. Qualcomm's Vulkan driver on the
Adreno 830 allocates every object IO-coherent with a cached CPU mapping
(write-through), as on the 722, so the argument is the same. Only the Adreno 830
under KGSL (Motorola razr ultra 2025) has been measured; the other 8xx parts
follow it without a test of their own. Measured on the 830 against `axfl3-004`,
replaying ARMSX2 GS dumps with four interleaved repetitions in alternating order,
each run started from a cooled phone: Sly 3 at 2x, GS-thread time per frame 10.30
to 9.30 ms (-9.7%, same draws, passes and copies in both arms); a heavy Spider-Man
3 scene at 2x, 12.14 to 12.01 ms (-1.1%); the same scene at 5x, where the GPU is
the limit, frame time 21.30 to 19.55 ms (-8.2%) and GS-thread time 16.15 to 14.87
ms (-7.9%). The same switch set through the `tu_override_uncached_as_cache_coherent`
drirc option on `axfl3-004` gave -1.2% at 2x and -7.7% at 5x on that scene. Final
frames were pixel-identical to `axfl3-004` on all 22 dumps of the accuracy corpus
(4 frames each, no differing pixel). The 830 was tested by replays only, not by
playing the app.

**Adreno 845 and 850 (`freedreno: Add Adreno 845 and 850`).** Device table rows for
two parts upstream has none for, so Turnip finds a device on them instead of none.
They are gen2 parts like the a840, with the chip ids, slice counts and GMEM sizes of
the kernel's GPU catalog (the 850 with three slices reads 0x44051431, the 845
0x44041430) and the 840's context registers and cache sizes. The two-slice ids of
both follow the kernel's slice-count rule and have not been seen. Neither part has
been run.

**Wayland build switch (`wsi/wayland: let a build opt out of wl_fixes …`).** Lets
the ARM Linux build target an older `libwayland` than the build host has. It changes
nothing unless the build defines `WSI_WL_NO_FIXES`.

**Compressed swapchain buffers on Android (`vulkan: optional compressed (UBWC)
swapchain buffers`, `… report the compressed swapchain usage in
androidHardwareBufferUsage too`, `u_gralloc: find the UBWC flag in a handle without
the magic on Android 16`, `vulkan: ask for a compressed swapchain buffer by
default`).** Turnip asked gralloc for linear swapchain buffers; Qualcomm's driver
asks for UBWC-compressed ones. On a device whose panel is portrait and shown
landscape (RG 55G1, Retroid Pocket Duo) the display hardware can rotate a compressed
buffer but not a linear one, so SurfaceFlinger composed every frame of the game
layer on the GPU. The swapchain now asks for compressed buffers, through both the
gralloc-usage and the `androidHardwareBufferUsage` paths (Android 15 and later use
the second), and the gralloc fallback reads the UBWC flag from Android 16 handles
that carry no magic, without which the Duo's picture was garbage. Measured in
ARMSX2: RG 55G1 GPU busy 98% to 78%, with SurfaceFlinger's 16.5% gone; Duo 53% to
47% (Shadow of the Colossus) and 63% to 51% (Burnout 3). The Retroid Pocket Nova,
whose platform already shows the game unrotated, is unaffected.
`TU_SWAPCHAIN_UBWC=0` turns it off.

**Rotated presents on Wayland (`wsi/wayland: sort surface formats by preference`,
`wsi: add vkCmdBlitImage2 to the dispatch table`, `wsi/wayland: support rotated
preTransform`, `… add optional pre-rotated presents`, `… keep the modifier on
feedback changes when pre-rotating`, `… resend a rotated buffer transform with every
present`, by sunshineinabox; `… report the pre-rotation transform to apps that rotate
themselves`, `… keep an app-rotated swapchain on feedback changes too`).** On a
handheld whose panel the compositor rotates (sway `transform` on ROCKNIX), every
client buffer was rotated on the GPU by the compositor and could not be scanned out.
The Wayland swapchain now accepts a rotated `preTransform` and tags the buffers with
the matching `wl_surface` buffer transform, so an app that renders rotated (ARMSX2
does, reading the rotation from its toolkit) is scanned out directly. A swapchain
that is rotated keeps its buffers while its modifier is still offered, since the
dma-buf feedback changes each time the compositor starts or stops scanning it out.
For apps that render unrotated, the driconf option `vk_wsi_wayland_prerotate` (the
output's rotation in degrees) blits each present into a rotated buffer with
`VK_QCOM_rotated_copy_commands`, and `vk_wsi_wayland_prerotate_report` reports that
rotation as `currentTransform` instead, for apps that rotate themselves. Both are
off by default. Measured with ARMSX2 on a rotated-panel ROCKNIX handheld (MQ65):
sway's GPU time 41.7 ms/s to 0, with the emulator's own buffers scanned out.

## How the emulator knows it is running one of these builds

Every pack is built with `MESA_GIT_SHA1_OVERRIDE=<tag>`, so
`VkPhysicalDeviceDriverProperties::driverInfo` reads, for example,
`Mesa 27.0.0-devel (git-axfl2-003)`. The `axfl<N>-` prefix names the *fix generation*
the build carries: generation 1 is the Adreno 6xx change, generation 2 adds the
Adreno 7xx change, and generation 3 (from `axfl3-001`) adds the draw replay cost in
the autotuner, which the emulator's feedback-loop handling may rely on. Emulators
that only know generation 2 treat 3 as 2. ARMSX2's driver database trusts the barrier-less in-pass read
only when it sees that prefix from a Turnip driver, and falls back to its own
barriers on every other driver. A pack built from this tree without the tag is a
correct driver that the emulator treats as stock.

## Releases

Each GitHub release is one driver build, with up to two assets:

- `turnip-<tag>-android.zip` — an [adrenotools](https://github.com/bylaws/libadrenotools)
  driver pack (`meta.json` + `libvulkan_freedreno.so`, plus our `MANIFEST.json`
  recording the source commit, patches, and build options). The ARMSX2 Android app
  lists these under **Settings → GPU driver → ARMSX2 · turnip** and installs them with
  one tap; any other adrenotools host (Yuzu-family emulators, Winlator…) accepts the
  same zip.
- `turnip-<tag>-aarch64.tar.gz` — the same driver built as a Khronos ICD for ARM
  Linux (ROCKNIX): `libvulkan_freedreno.so`, its ICD JSON
  (`freedreno_icd.aarch64.json`) and a `run-with-turnip.sh` wrapper that points
  `VK_DRIVER_FILES` at it.

The `.sha256` files beside each asset are the checksums the build recorded.

Releases are built by GitHub Actions (`.github/workflows/armsx2-release.yml`), not on
anyone's machine. Pushing a tag such as `axfl3-002` builds both assets from the tagged
commit, runs the load checks, and creates a draft release; the notes are written and
the draft published by hand. `.github/armsx2/README.md` has the steps.

## Building

Android packs are built with the NDK (r28c) against API 29, as a HAL (`HMI`
entry point), with the same options every community Turnip pack uses:

```
-Dplatforms=android -Dplatform-sdk-version=29 -Dandroid-stub=true
-Dandroid-strict=false -Dandroid-libbacktrace=disabled
-Dvulkan-drivers=freedreno -Dfreedreno-kmds=kgsl
-Dgallium-drivers= -Dglx=disabled -Degl=disabled -Dgbm=disabled
-Dopengl=false -Dgles1=disabled -Dgles2=disabled -Dllvm=disabled
-Dvideo-codecs= -Dvulkan-layers= -Dtools= -Dshader-cache=enabled
-Dglvnd=disabled -Dbuild-tests=false -Dvalgrind=disabled
-Dlibunwind=disabled -Dlmsensors=disabled -Dperfetto=false
-Dstrip=false -Dsplit-debug=disabled --buildtype=release -Db_ndebug=true
-Dc_args='-Wno-error -march=armv8-a -moutline-atomics' (and the same for cpp_args)
```

`-Dandroid-strict=false` is load-bearing: with it on, Mesa hides
`VK_KHR_dynamic_rendering`, `VK_KHR_synchronization2` and the local-read
extensions behind an Android-CTS whitelist keyed by API level, and the emulator
needs them. `-moutline-atomics` keeps one pack safe on ARMv8.0 Adreno 610 parts.
`MESA_GIT_SHA1_OVERRIDE` supplies the tag described above. The ARM Linux builds use
the equivalent non-Android option set with the X11 and Wayland platforms
(`-Dplatforms=x11,wayland`, built with `WSI_WL_NO_FIXES`) and the default (msm) kernel
interface. Builds before the GitHub Actions workflow (up to `axfl3-001`) were Wayland
only.

The build scripts are in `.github/armsx2/`.

## Licence

Mesa's licence applies unchanged; see `docs/license.rst`.
