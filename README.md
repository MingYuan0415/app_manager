**English** | [简体中文](README_ZH.md)

# MicroTech App Manager 0.7.1

`layers/app_manager` provides the application runtime on the ESP32-S3, static
App registration, App/Page navigation, LVGL Screen transitions, display sleep,
input routing and app-level PM. Business apps live in `layers/apps/`; the system
assembly entry point is `main/app_runtime.c`.

The core constraints of 0.7.1 are: the navigation model and all LVGL objects are
modified only by the UI worker; apps and Pages use static App descriptors and
App-private routes; every mounted Page owns an independent Screen; all
synchronous and asynchronous navigation goes through the same fixed-capacity
command gateway. Edge back presents gesture feedback only on the permanent Sys
Layer; Page Screens always switch through the existing navigation animation and
never track the finger in real time.

## 1. Design Invariants

The following constraints are public behavior and should not be changed in a
local refactor:

1. The UI worker is the only writer of the nav model, page lifecycle and LVGL
   objects.
2. At most 8 Apps physically reside and 12 Pages are retained; page-private
   memory comes from a fixed arena.
3. A stable foreground mounts exactly one Page Screen; during animation the
   source and target are temporarily retained together.
4. Background Apps retain navigation and private state, but no Screen, timer,
   subscription, input or active session.
5. When `ONPAUSE` or `ONSTOP` cleanup fails, the instance, handles and cleanup
   ownership are retained so the cleanup can be retried.
6. App descriptors, Page routes and Page definitions are immutable objects for
   the whole firmware lifetime.
7. A navigation command completes only after animation, lifecycle and required
   cleanup have finished.
8. Screen sleep and deinit first fast-forward the current animation, then enter
   a stable page state and close new admission.
9. PM generation/commit, mailbox timeout and display DMA fence semantics remain
   independently valid.
10. During cold start, physical keys and inactivity PM stay closed; they open
    only after the first frame, the panel and the dependent services have
    committed.
11. The edge back indicator and availability markers belong only to the Sys
    Layer; its pass-through read gate never enters the Page Screen lifecycle.
12. Gesture tracking only updates the indicator; the Page Screen position,
    opacity and style never track the finger in real time.

## 2. Module Responsibilities

| Path | Responsibility |
| --- | --- |
| `app_core/include/app_manager_types.h` | descriptor, Typed Blob, navigation, animation, lifecycle and hardware port types |
| `app_core/include/app_manager.h` | App, navigation, query, UI dispatcher, display and PM public API |
| `app_core/include/app_manager_config.h` | BSP, resource, residence policy and default animation configuration used by the assembly layer |
| `app_core/src/app_manager_builtin.c` | static App registry, route validation and queries |
| `app_core/src/app_manager_nav_model.c` | App/Page fixed slots, doubly linked lists, arena and model invariants |
| `app_core/src/app_manager_navigation.c` | fixed-capacity sync/async command gateway and timeout semantics (product baseline 8 slots) |
| `app_core/src/app_manager_lifecycle.c` | lifecycle execution, residence policy, failure rollback and cleanup ownership |
| `app_core/src/app_manager_presentation.c` | neutral Screen, Page Screen, full-resolution snapshot/Image transition, native fallback and touch barrier |
| `app_core/src/app_manager_back_gesture.c` | Pass-through read-callback edge gate, programmatic A8 Canvas indicator, back-target gating and runtime switch |
| `app_core/src/app_manager_mailbox.c` | fixed-capacity dispatcher from any task to the UI worker |
| `app_core/src/app_manager_lvgl_adapter.c` | LVGL, display, touch, font, resource and suspend/resume transactions |
| `app_core/src/app_manager_task_switcher.c` | Sys Layer system task switcher: vertical task stack, per-row close (button or swipe left), confirmed clear all, device memory overview and lifecycle cooperation |
| `app_core/src/app_manager_charging.c` | Sys Layer charging surface: power-snapshot edge latch, percentage refresh, complete physical-key ownership and screen-suspend handling |
| `app_core/src/app_manager_control_center.c` | Sys Layer overview, App cards, settings links and bottom handle |
| `app_core/src/app_manager_control_detail.c` | Shared level editor, mute and power confirmation surfaces |
| `app_core/src/app_manager_pm*.c` | app-control, input merging, display PM and system standby cooperation |
| `app_core/linker.lf` | retains the single App descriptor link section |
| `app_core/tests/host/` | model, registry, gateway, lifecycle, mailbox, control, PM and adapter tests |
| `app_theme/` | seven semantic font roles, Warm Dark colors and the default LVGL theme |

The main dependencies are:

```text
ordinary task / UI callback / lifecycle callback / Sys Layer gesture
                    |
                    v
        navigation command gateway (8)
                    |
                    v
             UI worker mailbox
                    |
        +-----------+-------------+
        |           |             |
        v           v             v
    lifecycle    nav model    presentation
        |                         |
        v                         v
 static app routes         LVGL Page Screens
```

`app-control` is an independent serial domain for display, brightness, input and
standby policy. It requests UI pause/resume through the mailbox and never
modifies the nav model or page objects directly.

## 3. Fixed Capacity and Runtime Model

| Resource | Limit | Behavior when full |
| --- | ---: | --- |
| Resident App slots | `CONFIG_APP_MANAGER_MAX_RESIDENT_APPS` (default 8) | Reject or evict according to the residence policy |
| Page slots | `CONFIG_APP_MANAGER_MAX_PAGE_INSTANCES` (default 12) | `ESP_ERR_NO_MEM` |
| Navigation command slots | `CONFIG_APP_MANAGER_NAV_COMMAND_CAPACITY` (product baseline 8, Kconfig default 24) | `ESP_ERR_NO_MEM` |
| App/Page ID | at most 31 bytes plus `\0` | `ESP_ERR_INVALID_ARG` |
| Typed Blob | 96 bytes, of which 88 bytes are payload | `ESP_ERR_INVALID_ARG` |
| Animation duration | 1..2000 ms, 0 means use the default | `ESP_ERR_INVALID_ARG` |

With `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`, the navigation model,
navigation commands, control center and task switcher store their state in
PSRAM. Navigation semaphores use internal RAM.

Read-only images generated by the build are aggregated by the Apps/App Theme
manifests; the assembly layer uses `app_manager_image_resource_config_t` to map
product semantic IDs to mmap asset indexes. The App descriptor binds the app
icon with `uint32_t icon_id`, the recent-task snapshot copies that ID, and the
task switcher centers the primary export in a 52 px window, falling
back to an LVGL symbol when the resource is missing or the ID is zero. At init,
App Manager creates a small descriptor table in PSRAM and validates the LVGL 9
BIN magic, dimensions, even stride, payload length and semantic ID uniqueness.
The expected format is `RGB565` for opaque backgrounds and `RGB565A8` for
images with a separate alpha plane. It sorts the table in place by semantic ID before
publishing it for binary search. The pixel payload points directly at the
mmap Flash address of the `res` partition. The descriptor returned by
`app_manager_get_image()` lives until `app_manager_deinit()`, so all LVGL Image
objects must be destroyed first by the normal page lifecycle.

`APP_MANAGER_IMAGE_VARIANT(id, variant)` keeps the 16-bit base artwork ID in
the low half of a lookup key. The high half selects a design size, background
strip or sprite part. Zero selects the primary export. `app_manager_get_sized_image()`
looks for the requested design size and then the primary image. The control
center draws the selected resource at its native size.

Each App node owns an independent Page stack; the App nodes themselves form the
foreground history:

```text
App history:  home <-> settings <-> setup
                                      ^ active_app

settings:     root <-> power <-> about
                                  ^ current_page
```

The page arena is split into slots by `APP_MANAGER_MAX_PAGE_INSTANCES`; the size
of each slot is defined solely by `CONFIG_APP_MANAGER_PAGE_STATE_BYTES`. The
`memory_size` of a Page definition must not exceed
`APP_MANAGER_PAGE_STATE_BYTES`; page allocation and release only zero the
declared range. `app_manager_this_page_memory()` is valid only during the
current lifecycle callback; ops reach the same Page state through the
callback-scoped context. The pointer must not be kept after the page has been
released successfully.

When `app_manager_config_t.max_resident_apps` is 0,
`CONFIG_APP_MANAGER_MAX_RESIDENT_APPS` is used. The residence policies are:

- `APP_MANAGER_RESIDENT_REJECT`: reject new Apps once the limit is reached.
- `APP_MANAGER_RESIDENT_EVICT_OLDEST_BACKGROUND`: evict the oldest, non-pinned
  background App.

`APP_MANAGER_APP_FLAG_PINNED` prevents automatic eviction and ordinary
background cleanup. HOME should be marked pinned; by default double-clicking
HOME opens the system task switcher and a single HOME click first closes the
task switcher or control center when that surface is visible, otherwise it
routes by the current active App: on Home's root page enter the app directory;
on a Home sub-page, or in any other App, return to the HOME root page. Both
gestures are configurable (see section 10.1). To release other background Apps, submit
`APP_MANAGER_NAV_OP_CLEANUP_BACKGROUND`.

## 4. Static Registry and App-owned Routes

A Page implementation is described by an immutable definition, and an App
explicitly selects its navigable pages through a private route table:

```c
static const app_manager_page_definition_t s_example_root_definition =
{
    .handler = _example_page_handler,
    .memory_size = sizeof(example_page_state_t),
};

static const app_manager_page_route_t s_example_routes[] =
{
    {
        .page_id = "root",
        .definition = &s_example_root_definition,
        .user_data = NULL,
    },
};

APP_MANAGER_APP_EXPORT(example, 0U, "example", "example", "root",
                       APP_MANAGER_APP_FLAG_NONE, s_example_routes);
```

Only App descriptors are written to `.app_manager_apps`; `app_core/linker.lf`
applies `KEEP()` to that section and generates the start and end symbols. The
definition and route tables are ordinary `const` objects reachable through the
App descriptor, and there is no separate Page link section. Host tests have no
ESP-IDF linker fragment, so internal fixtures may install a firmware-lifetime
App array through `app_manager_register_builtin_descriptors()` from
`app_manager_builtin.h`; that function is not a runtime registration API.

Initialization validates everything once against the compile-time per-page
capacity:

- App IDs and Page IDs are non-empty with valid lengths;
- App IDs are globally unique and Page IDs are unique within an App;
- flags are valid, and the route array is non-empty and matches its count;
- the root Page of every App exists exactly in its own route table;
- route definitions are non-null, and a definition must set exactly one of
  `.handler` or `.ops`;
- the definition `memory_size` does not exceed `APP_MANAGER_PAGE_STATE_BYTES`.

The same Page ID may exist in different Apps, and the same definition may be
referenced by multiple App routes. Each route owns its own `page_id` and a
stable, unmanaged `user_data`, while every page instance still gets independent
private memory and navigation stack. Shared pages must be explicitly opted in by
the target App; navigation returns `ESP_ERR_NOT_FOUND` when no route is bound,
and public boolean queries such as `app_manager_is_page_present()` return
`false`. All descriptors, routes and definitions live for the entire firmware
runtime; there is no dynamic App, provider, lease, runtime bare-handler creation
or free-mount interface.

## 5. Typed Blob and New Intent

Navigation arguments use a fixed 96-byte versioned value:

```c
typedef struct app_manager_typed_blob
{
    uint16_t version;
    uint16_t type;
    uint16_t size;
    uint16_t reserved;
    uint8_t payload[88];
} app_manager_typed_blob_t;
```

When a command is submitted, the request, the ID strings and the whole blob are
copied into the command slot, so the caller may release the request and ID
storage as soon as the call returns. The `context` of an asynchronous completion
is not copied, and the caller must keep it valid until the completion runs.

A valid blob must satisfy:

- `version == APP_MANAGER_TYPED_BLOB_VERSION`;
- `size <= APP_MANAGER_TYPED_BLOB_PAYLOAD_BYTES`;
- `reserved == 0`.

When an App/Page is first created, the arguments are already readable through
`app_manager_this_page_arguments()` before `ONSTART`. A repeated RUN of an
existing App, or OPEN of an existing Page, fully replaces the previous arguments
and sends `ONNEWINTENT`. For a background target, `ONNEWINTENT` happens before
its `ONMOUNT/ONRESUME`; if the target is in the foreground the Screen is still
available, but UI may only be created in `ONMOUNT`.

## 6. Page Lifecycle

A normal page instance follows:

```text
ONSTART -> ONMOUNT -> ONRESUME -> ONPAUSE -> ONUNMOUNT -> ONSTOP
```

`ONNEWINTENT` is a side-channel message that delivers new arguments to an
existing instance and does not replace the phases above. In ordinary navigation,
after the source successfully `ONPAUSE`s, the target receives `ONRESUME` before
presentation start and the target first frame. At that point the target already
owns foreground active resources but the nav model has not committed yet; it
becomes the stable foreground only after the animation ends successfully and
source cleanup completes. If it fails before the commit, a target that already
RESUMEd receives a compensating `ONPAUSE`, so pages must allow one
`ONRESUME -> ONPAUSE` pair to occur in a navigation attempt that never became
stably visible.

| Message | Ownership boundary | What should be done |
| --- | --- | --- |
| `ONSTART` | The Page instance and private memory start to exist | Initialize non-visual state and invalid values for long-lived handles |
| `ONMOUNT` | The framework has created the Screen for this Page | Create UI only under `app_manager_this_page_screen()` |
| `ONRESUME` | The source has paused, the Page is about to join the target first frame; nav has not committed | Start timers, subscriptions, input and active sessions |
| `ONPAUSE` | The Page leaves the foreground, or an uncommitted navigation is compensating a rollback | Stop timers, unsubscribe, close input and active sessions |
| `ONUNMOUNT` | The Screen is still accessible | Delete page UI and clear all LVGL object pointers |
| `ONSTOP` | The Page instance is about to be released | Release remaining non-visual resources; no Screen is available here |
| `ONNEWINTENT` | The arguments of an existing instance have been updated | Read and consume the latest Typed Blob |

Resource placement rules:

- `ONMOUNT/ONUNMOUNT` manage LVGL UI only.
- `ONRESUME/ONPAUSE` manage foreground active resources only.
- `ONSTART/ONSTOP` manage page instance-level non-visual state.
- Timers, subscriptions, input and active sessions started by `ONRESUME` can
  produce side effects during the animation; callbacks may only operate on the
  target's own mounted Screen and must not implicitly assume that the animation
  has finished or the nav model has committed.
- `ONRESUME/ONPAUSE` must be compensable as a pair. When `ONPAUSE` cleanup
  fails, retain the valid handles and report the error; do not destroy UI early
  or assume the source has been restored.
- Do not use `lv_screen_active()` as the page root; during an animation it does
  not represent the owner of the current lifecycle callback.
- Lifecycle callbacks, ops context, `this_page_*` return values and route
  `user_data` do not provide cross-task UI ownership.
- Cleanup errors may only be reported from `ONPAUSE` or `ONSTOP`.
- The framework preserves the vertical scroll offsets of up to four scrollable
  descendants when a Page Screen is deleted during `UNMOUNT`, and restores them
  after the next `ONMOUNT`. Each descendant is addressed by a child-index path of
  at most eight levels. This keeps the visible position across back/forward
  navigation, app switching and screen pause/resume for the lifetime of the Page
  instance. Pages still create their UI from a clean tree in `ONMOUNT`; no page
  code needs to retain LVGL pointers. `ONNEWINTENT` discards a pending scroll
  snapshot only when argument presence or content changes; an argument-less or
  identical-intent reentry preserves the snapshot.

## 7. Per-Page Screen and Transition Engine

presentation initializes one permanent neutral Screen. Before MOUNT the
framework creates an independent LVGL Screen for the Page and deletes it after
UNMOUNT. A stable foreground has exactly one Page Screen; background pages have
no LVGL objects. With `CONFIG_APP_MANAGER_PRESENTATION_SNAPSHOT_ANIMATION`,
each eligible animation allocates two full-resolution RGB565 snapshots in
PSRAM only: 329,728 B each on a 368 x 448 panel, 659,456 B total (644 KiB).
Immediate switches allocate neither buffer. Completion, cancellation and
fallback release the buffers after deleting any overlay. An allocation failure
affects only the current transition.

For a valid non-`NONE` transition the backend first captures the source and the
target, then places both Images into a full-screen opaque child overlay on the
target Screen and animates only the Images; the target therefore stays active
once the animation starts while its live object tree is covered by the overlay.
The two Images cover the entire overlay together, so the overlay retains its
opaque cover check but skips its own background fill.
When the animation completes, the overlay is deleted first and only then is the
existing lifecycle completion delivered, so source cleanup never runs while an
Image still references a snapshot. Disabling snapshot animation or encountering
a snapshot resource/capture/object/animation failure falls
back automatically to the native `lv_screen_load_anim()` path. The native call
still uses `auto_del=false`, and final Screen deletion continues to be decided
by the lifecycle. A non-empty Page Screen must have at least one opaque direct
child covering the full screen, and the whole object tree must not set
`LV_OBJ_FLAG_OVERFLOW_VISIBLE`; a transparent root or a page that needs
off-screen drawing falls back to the native animation for that transition.

14 real effects plus one configuration placeholder are supported:

| Category | Enum |
| --- | --- |
| Configuration placeholder | `DEFAULT` |
| Immediate switch | `NONE` |
| Fade | `FADE` |
| Cover | `COVER_LEFT`, `COVER_RIGHT`, `COVER_UP`, `COVER_DOWN` |
| Push | `PUSH_LEFT`, `PUSH_RIGHT`, `PUSH_UP`, `PUSH_DOWN` |
| Reveal | `REVEAL_LEFT`, `REVEAL_RIGHT`, `REVEAL_UP`, `REVEAL_DOWN` |

Four default transitions are stored in `app_manager_config_t`:

| Scenario | Default |
| --- | --- |
| App forward | `FADE`, 220 ms |
| App back | `FADE`, 220 ms |
| Page forward | `PUSH_LEFT`, 220 ms |
| Page back | `PUSH_RIGHT`, 220 ms |

Each `app_manager_nav_request_t` may override the effect and duration. `DEFAULT`
uses the scenario default effect; a duration of 0 uses the scenario default
duration; `NONE` always disables the animation and ignores the duration.

### 7.1 Commit Order

App/Page forward:

```text
target START or NEW_INTENT
target MOUNT
source PAUSE
target RESUME
presentation start, commit the target first frame and play source -> target
source UNMOUNT
commit nav model
complete command
```

Page back or App exit:

```text
target MOUNT (neutral when there is no target)
source PAUSE
target RESUME (skipped when there is no target)
presentation start, commit the target first frame and play source -> target/neutral
source UNMOUNT -> STOP
commit nav model
complete command
```

The target `ONRESUME` precedes presentation start, so its timers, subscriptions,
input and active sessions are already running for the whole animation; the
transparent barrier only blocks LVGL touches and does not withdraw service
requests, event callbacks or other external side effects produced by those
resources. The target lifecycle callback may update its own Screen at this
point, but must not judge whether navigation has committed from active/present
queries.

When presentation cannot start, the framework degrades to `NONE` and continues
with the post-animation cleanup and commit if the target can be loaded
immediately; otherwise it first sends a compensating `ONPAUSE` to the target,
then restores the source (START/MOUNT/immediate load/RESUME), and finally
UNMOUNTs the target and rolls back its created state. A source `STOP` failure
after the animation uses the same compensation order and still completes the
command with the original error. If the compensating target PAUSE fails, the
framework must not UNMOUNT the target or RESUME the source; it keeps the target
Screen and active resources and commits it as the foreground, completing the
command with the original error. Depending on the transition type, the source is
retained as a `UNMOUNT_ONLY`, `DESTROY_PAGE` or `DESTROY_APP` cleanup owner; the
next navigation retries that action first, so two pages never hold a foreground
session at the same time. `UNMOUNT_ONLY` does not STOP a background resident
Page; `DESTROY_APP` destroys only the page, Screen and runtime node, and the
static descriptor always stays valid.

`BACK_TO` plays one animation between the start point and the final target only;
intermediate pages run STOP/free from stack top to bottom, and pages already
removed successfully before a cleanup failure count as an allowed partial
commit.

During an animation presentation places a transparent touch barrier on the Sys
Layer. It blocks LVGL touches only, not HOME, POWER or app-control. When new
navigation arrives, the current animation is first pushed to its completion
callback and stable target, and then the next command in the FIFO runs. Screen
creation or animation start failures follow the degradation or compensating
rollback rules above; no failure may bypass target PAUSE, lose cleanup ownership
or produce two active sessions.

`app_manager_is_transitioning()` distinguishes the temporary animation state.
During an animation the topology queries such as active/present/userdata return
the same conservative values as a paused Screen, so `false` or `NULL` must not
be read as the instance having been destroyed.

### 7.2 Sys Layer Edge Back

Edge back is a system-level input of the app-manager and belongs to no App or
Page. The framework installs a pass-through read-callback gate on the touch
input device and keeps two non-clickable Sys Layer availability markers at the
left and right edges. Across the whole screen, the callback measures each
touch sample from the initial press. If either axis exceeds the direction
slop, that contact can no longer trigger a click or a subsequent long press,
even if the finger returns to its starting point. LVGL still receives drag,
scroll and release events.

Back requires a press inside an edge region followed by inward movement
through the gesture-start distance. Until then the widget beneath the edge
handles taps and scrolls. Once a real gesture is classified,
the controller calls `lv_indev_wait_release()` so the original press cannot
turn into a click and takes over the remaining pointer sequence. The gate
gives system surfaces their own ownership: an edge gesture over the control
center or task switcher dismisses the topmost system surface on release.
An open adjustment or confirmation returns to its source. A modal sheet with
an input barrier keeps the press. The gesture feedback is an independent
`64x144` A8 Canvas indicator that accepts no clicks
and never enters the Page MOUNT/UNMOUNT lifecycle. The framework carries no
static images and depends on neither LVGL Vector nor ThorVG; the arc-shaped
alpha mask is generated programmatically with Q15 integer arithmetic at init.
The indicator slides in horizontally from outside the screen edge that owns the
gesture; both side labels use `LV_SYMBOL_LEFT` and never switch to
`LV_SYMBOL_RIGHT`.

A valid gesture must satisfy all of:

- the global edge back switch is enabled;
- the Screen is in a stable interactive state, with no page animation, Screen
  suspend or deinit;
- the current page has a valid back target;
- the pointer starts inside the left or right edge start region, travels
  inward at least the gesture-start distance without a dominating vertical
  movement, and reaches the commit threshold.

The 0.7.1 geometry parameters are computed from the display resolution and
clamped to lower and upper bounds:

| Parameter | Rule |
| --- | --- |
| Edge start width | 8% of screen width, clamped to 24..32 px; 29 px on a 368 px wide screen |
| Gesture start distance | Equal to the edge start width; the first deliberate inward travel before the gesture claims the press |
| Commit distance | 15% of screen width, clamped to 48..80 px; 55 px on a 368 px wide screen |
| Direction slop | 3% of screen width, clamped to 10..16 px |
| Armed release hysteresis | 1/5 of the commit distance, clamped to 10..18 px |
| Canvas size | fixed 64x144 px, never scaled or deformed during the gesture |
| Indicator Y anchor | centered on the touch point at press time, clamped to an 8 px vertical margin, fixed within the gesture |
| Indicator style | fixed `APP_THEME_COLOR_PLUME_HI` (`#393430`), opacity 220; only the contour edge uses 1 px alpha antialiasing |

The Canvas uses one fixed 9,220-byte draw buffer (64x144 A8 plus 4 B alignment
slack) in external RAM BSS (`APP_MANAGER_EXT_BSS` -> `.ext_ram.bss`; the product
enables `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY`) and allocates no memory
during the gesture. The arc is computed per row: the row coordinate is first
normalized to Q15 with `u = abs(2*y-(H-1))/(H-1)`, then
`smooth = u * u * (3 - 2 * u)` and `depth = 62 - (62 - 28) * smooth` narrow the
effective depth smoothly from 62 px in the middle to 28 px at the top and
bottom ends. The left side fills `[0, depth)` and the right side fills
`[64-depth, 64)`; both directions share the same buffer and regenerate the
mirrored contour and invalidate the Canvas only when the capture side changes.

The horizontal direction locks once the inward displacement reaches the slop and
the vertical displacement is no more than twice the inward displacement. Before
the lock, the sequence is suppressed only when the vertical displacement reaches
two slops and is greater than twice the non-negative inward displacement;
diagonal movement between those two conditions stays pending and keeps
observing, so a slight vertical offset does not cause a false cancel. An obvious
outward movement larger than one slop still cancels immediately. Reaching the
commit distance enters armed; only a retraction below "commit distance minus
hysteresis" leaves armed, so jitter around the threshold does not flip the state
repeatedly.

Home's root page never has a gesture back entry even when the global switch is
enabled; a Home sub-page returns to its previous Page. Other Apps return to the
previous retained Page. At the bottom of the stack, gesture back requires a
previous App in the App history. With no target the edge markers
stay inactive and edge input continues through the normal LVGL hit-test.

During gesture tracking the framework only updates the Canvas horizontal
position by `inward / trigger_distance`. The left X moves from `-64` to `0`, the
right X moves from the screen width to "screen width minus 64"; the Canvas size,
contour, opacity and Y anchor stay unchanged throughout. The `LV_SYMBOL_LEFT`
Label is a Canvas child, appears only after ARMED is entered and hides
immediately once a retraction leaves ARMED. The Page Screen coordinates,
opacity, style and active state do not change with the finger in real time, and
no full-screen snapshot is created. Gesture tracking never captures a
snapshot; when the threshold is not reached before release, the direction is
wrong, input is cancelled or the state is preempted, only the indicator is reset
and no navigation command is produced; after the threshold is reached one
existing asynchronous `BACK` is submitted, and the default animation of the
Page/App back scenario performs the actual Screen switch.

On press the gesture controller takes a navigation epoch token and keeps
validating it while moving and on release. If another navigation gained
admission in the meantime, the token becomes invalid at once, the gesture only
hides the indicator and does not submit a stale `BACK`; the conditional commit
on release also re-checks the epoch and the current source App. After a
successful submit the command still enters the unified fixed-capacity command
FIFO; no second navigation queue is created.

New navigation, Screen suspend or deinit cancels an unsubmitted pointer sequence
and hides the indicator; Screen resume or a stable navigation end recomputes
whether the current page may capture. A gesture `BACK` that already gained
navigation gateway admission is not withdrawn by a later switch-off and still
reaches a stable state with the exactly-once completion semantics of ordinary
asynchronous navigation.

The runtime switch is public API and adds no `app_manager_config_t` field:

```c
esp_err_t app_manager_back_gesture_set_enabled(bool enabled);
bool app_manager_back_gesture_is_enabled(void);
```

The global switch defaults to `true` after successful initialization.
`app_manager_back_gesture_set_enabled(false)` blocks new gestures and resets an
unsubmitted indicator; `app_manager_back_gesture_is_enabled()` reports only this
global policy value and does not mean the current page necessarily has a back
target. On Home, with no App history, while the Screen is paused or during an
animation the policy value may still be `true` while effective capture is
`false`; before initialization and after deinit the getter returns `false`. The
setter returns `ESP_OK` when the policy is already applied or saved for the next
Screen resume, otherwise it returns an admission or UI dispatcher error.
A Page calls `app_manager_this_page_bind_back()` during `ONMOUNT` for the
lifetime of the mounted page. The framework shows that control only when a
back target exists and either the global switch is off or the App runs an
exclusive flow.
Business pages must not access or rearrange the Sys Layer gesture diagnostic
markers directly.

### 7.3 Control Center

The control center runs on the LVGL Sys Layer. The pointer read callback
tracks presses in the top 24 px, leaving 76 px at each corner for page
controls. Taps reach the page. A predominantly downward drag claims the
gesture after 8 px and opens the sheet on release at 48 px or more.
Tap the top or side margin, swipe back from an edge, press HOME with its
default binding or navigate to another page to dismiss the sheet.

The opaque sheet moves vertically over 140 ms without dimming the underlying
page. A full-screen shield blocks child input until the transition settles.
Exit clears public visibility immediately but keeps the band disabled until
the sheet is hidden. Screen off, standby, navigation, policy disable, `hide()`
and deinit cancel motion and hide immediately. The first open builds the
controls after the adapter is ready to resolve images.

The header shows the time on the left and the date on the right. When time
is unavailable it displays "控制中心" and "时间未同步". Ongoing activities
come first. The paired brightness and volume rows show read-only percentages
and open the corresponding editor. Wi-Fi and Bluetooth tiles are paired, show
their state and open the corresponding Settings page with
`APP_MANAGER_NAV_OP_OPEN_PAGE`. A connected SSID can be abbreviated.
Unavailable radios and a changing Bluetooth policy disable their tiles.
Mute, screen off and supported standby each open a separate confirmation.
The brightness and volume editors and mute show "完成", while screen off and
standby confirmations show "取消".

`app_manager_level_editor_open_async()` submits a request for one level.
The editor covers the source, either an App or the mounted control center.
Back cancels any unfinished adjustment and returns to the same source.
When the speaker is muted, the volume editor shows “已静音 · 解除后生效”.
Adjusting the saved level keeps the speaker muted.
The following rules apply to both levels.

- Pressing establishes an origin without changing the level. Horizontal
  motion adjusts the displayed percentage in fine steps. Beyond a quarter
  of the pad width, the rate increases. Only release inside the pad at a
  changed value submits a commit.
- A vertical gesture, input reset or release outside the pad cancels the
  preview. A matching readback preserves the gesture. An external change
  takes precedence over an unfinished gesture.
- Brightness maps 0–100% onto 16–255. Cancellation restores the original
  raw value. A brightness key action or an accepted external write changes
  the revision, invalidating older previews, cancellations and queued editor
  commits. The editor reads the saved level after the PM worker finishes.
- During a volume drag, preview updates are spaced at least 60 ms apart.
  A failed preview or release triggers a readback. The editor restores its
  previous level without another storage request if the bridge still holds
  the temporary value. If the audio path disappears, the control center
  retries recovery after reconnection, even after the editor closes.
  A newer volume shortcut takes precedence over the pending recovery.
  Mute leaves the stored level intact. An unavailable audio path disables
  both audio entries.

The panel scrolls vertically when App cards are mounted. The fixed 52 px
bottom handle shows a direction glyph only when the content overflows, with
cards present. A tap returns
a scrolled panel to its top, or dismisses a panel already at the top.
Dragging the handle upward by 48 px closes the surface. A shorter drag
rebounds. A new upward swipe at the end of the page also closes it.

App cards: an App may optionally bind a static
`app_manager_control_center_card_ops_t` through
`APP_MANAGER_APP_EXPORT_META_CARD`. A provider is a serialized singleton view:
its pointer must be unique across all registered App descriptors and at most
one card may have it mounted at a time. The provider exposes `is_active`,
`mount`, `refresh` and `unmount`; all four callbacks are mandatory and execute
on the LVGL worker. `mount` receives a full-width, interactive App-owned host
and returns opaque state, `refresh` runs while the surface is open, and
`unmount` runs after the host tree has been deleted when the card ceases to be
active, the surface closes, navigation begins, the screen sleeps or the manager
deinitializes. A failed mount is retried after the initial attempt at most
three times while already mounted cards keep their hosts and state. Providers
are ordered by the App's `launcher_order`. The number of card providers is
independently capped by `CONFIG_APP_MANAGER_CONTROL_CENTER_CARD_MAX`; registry
validation rejects a product with more providers instead of silently dropping
cards at runtime. Music, Clock and Recorder use this contract for playback,
timer and recording cards respectively. The Clock provider keeps the countdown,
stopwatch and focus timers as independent rows, so concurrently active timers
remain visible. Each row opens the corresponding timer. Stopwatch elapsed
time includes hours. Playback and recording cards also open their source
with a single tap. A provider reads
only thread-safe service snapshots and submits non-blocking service or
navigation requests; it does not retain Page state, a Page Screen, an active
subscription or an LVGL object after `unmount`. `is_active` means an ongoing operation
currently warrants a card; a cold service availability or snapshot-read failure does not
activate one. Once mounted, the provider renders unavailable, error and busy states if
the backing service subsequently fails, and disables actions that are not valid in
those states rather than leaving stale actions visible. The full-screen transition shield,
not the card host, exclusively blocks input during the control center's
entrance and exit animations. A product that omits the App also omits its card
provider.

Service bridge: app_manager does not depend on
connectivity/device_link/time/audio; the control center reads and requests
through the injected `app_manager_control_center_ops_t` (an optional
`app_manager_config_t` field); `main/app_runtime_control.c` adapts it from
`connectivity_manager`, `device_link_service`, `time_service` and
`audio_service`. Radio tiles require both policy callbacks, and a tap opens Settings.
The volume row requires `get_volume` and `set_volume`. If
`set_volume_persisted` is absent, release only applies the volume. The ops getters run on the LVGL
worker and are non-blocking; the setters only enqueue (0 wait for Bluetooth) or
perform the short codec control transfer the audio service serializes. The
settle's one-byte flash commit is queued by `audio_service` to the chore worker,
so the LVGL worker never executes it. Persistence is therefore not
app_manager's concern: the `volume` key is owned by `audio_service`, which
restores it after `audio_service_init()` and clears it on a factory reset.
`main/app_runtime_control.c` only forwards the settle, so the surface keeps the
distinction between a drag preview and a committed level without knowing where
the level is stored.

Configurable key actions use the separate optional
`app_manager_key_action_ops_t` config field. `main/app_runtime_control.c` fills
it with the same `audio_service` reads, persisted volume step and mute calls used
by the control center; a NULL volume or mute callback pair makes the
corresponding actions unsupported and hidden as selectable values in the
Settings picker. The callbacks run on the app-control worker and must not
block; volume persistence stays owned by `audio_service`.

The pull gesture requires an active screen and a stable page. Exclusive
flows, modal sheets, the power menu, recent tasks and open detail views
take priority. Screen suspend pauses the Page before dismissing the sheet.

Runtime switch and public API:

```c
esp_err_t app_manager_control_center_show(void);
esp_err_t app_manager_control_center_hide(void);
bool      app_manager_control_center_is_visible(void);
esp_err_t app_manager_control_center_set_enabled(bool enabled);
bool      app_manager_control_center_is_enabled(void);
esp_err_t app_manager_level_editor_open_async(app_manager_level_t level);
esp_err_t app_manager_pm_request_standby(void);
bool      app_manager_pm_is_standby_supported(void);
```

`app_manager_pm_request_standby()` reuses the suspend path and enters standby
immediately after the screen turns off, without waiting for the configured
standby delay; any user activity or wake cancels that intent. On a product
without standby support it returns `ESP_ERR_NOT_SUPPORTED`, and callers must
hide standby controls using `app_manager_pm_is_standby_supported()`.

### 7.4 Charging Surface

The charging surface is a system-level interface of the app-manager
(`app_manager_charging.c`) and belongs to no App or Page. It creates one opaque
full-screen surface on the LVGL Sys Layer only when a valid charging snapshot
arrives. The surface is marked with the same `user flag 1` modal barrier used
by modal sheets, so an edge-back gesture cannot capture a press over it; a
touch press dismisses it immediately. Its only motion is a 120 ms opacity
fade-in of the content column, within the resolved `micro` motion budget.

Input ownership covers the complete physical key sequence. On the first
DOWN/CLICK/LONG_PRESS while the surface is visible, App Manager consumes the
event, posts the dismiss and still notifies PM user activity, so a dimmed panel
wakes even though the key never reaches the normal PM input path. The following
UP and CLICK are also consumed, so POWER cannot turn the screen off and HOME
cannot navigate after dismissing the surface; a long press consumes its trailing
UP without producing a click. The POWER long edge is forwarded when bound to
`POWER_MENU`.

The power bridge calls `app_manager_charging_update(info)` from the publisher
task. The first valid charging snapshot after initialization is treated as a
rising edge even when the device booted while already charging. The surface is
shown once per charging session; dismissal is latched until the charging state
falls and rises again. While visible, later snapshots update the percentage in
place; an unknown percentage (`battery_percent < 0`) renders as `--` rather
than a false `0%`. An invalid snapshot (`valid == false`) keeps the last valid
charging state latched instead of hiding the surface on a transient PMU sample
failure. A falling edge owns a generation-checked dismiss transaction: a
failed post keeps the generation latch, and the next charging snapshot retries
the dismiss; a new rising edge, screen suspend, or deinit also clears the latch.
The show path revalidates the generation after publishing `visible`, so an
unplug during the show window cannot leave a stale opaque surface. Screen suspend
hides the surface and cancels queued UI work without clearing the session latch,
so a normal wake does not replay it. If the screen sleep transaction aborts, the
adapter's surface snapshot calls the charging resume path and restores the
session that was visible before the failed suspend. If a screen-resume request
is rejected while suspended, the session stays latched and later charging
snapshots retry the resume before showing the surface. Deinit runs on the LVGL
worker and deletes the surface tree before presentation teardown.

```c
esp_err_t app_manager_charging_update(const app_manager_charging_info_t *info);
```

`app_manager_charging.c` centers the panel-specific theme image `0x57D0` in
a 96 × 96 px slot. It falls back to `LV_SYMBOL_CHARGE` when the image is missing.

## 8. Unified Navigation Gateway

All navigation uses `app_manager_nav_request_t`:

| operation | Semantics |
| --- | --- |
| `RUN` | Create an App, or bring an existing App to the foreground |
| `START_EXCLUSIVE` | Start the initial App with navigation confined to its own pages |
| `FINISH_EXCLUSIVE` | Replace the exclusive root with another App and retire the initial App |
| `EXIT` | Exit the specified App |
| `EXIT_SELF` | Exit the App that owns the calling lifecycle callback |
| `OPEN_PAGE` | Open a static Page; start or foreground the target App when needed |
| `BACK` | Return to the previous retained Page or exit the App at the bottom of its stack |
| `BACK_TO` | Return to a specified Page already present in the current App stack |
| `REMOVE_PAGE` | Delete the specified Page; deleting the current page is handled as BACK |
| `CLEANUP_BACKGROUND` | Retry cleanup of all non-pinned background Apps |

`EXIT_SELF` is accepted only inside a lifecycle callback and the request
`app_id` must be `NULL`; the gateway copies the owner ID before the callback
returns. Ordinary tasks or general LVGL events should use `EXIT`, `BACK` or
another explicit navigation operation.

`OPEN_PAGE` accepts only static Page IDs from the registry:

- on a cold start, create the root Page followed by the target Page if distinct.
  An App with `APP_MANAGER_APP_FLAG_TRANSIENT_ROOT` creates only the requested
  Page. Its optional root callback `resolve_entry` reads the current snapshot
  before mounting. It runs for a cold `RUN`, a `RUN` on the resident root
  and an explicit `OPEN_PAGE` for the root. It returns a static Page ID
  or `NULL` to open the root. A `RUN` on a resident non-root Page resumes it.
- if the App is in the background, bring it to the foreground;
- if the Page already exists, update the intent and perform a back-to;
- if the Page does not exist, create it and push it onto the target App page
  stack.

When pushing a new Page into a resident App, the framework retires a topmost
root marked by `APP_MANAGER_APP_FLAG_TRANSIENT_ROOT`, even when the App was in
the background. Switching Apps alone does not remove the root.

Routes with `.transient = true` retain Back history within a multi-page flow.
Pushing a non-transient Page retires consecutive transient Pages from the top
of the target stack, preserving earlier ordinary Pages. Both retirement rules
run during transition finalization, before navigation completion, without a
second mailbox request. If STOP fails, navigation reports the error and attempts
to restore the source. Already stopped instances are not restarted.

### 8.1 Synchronous API

```c
app_manager_nav_request_t request =
{
    .operation = APP_MANAGER_NAV_OP_RUN,
    .app_id = "settings",
    .transition = {.effect = APP_MANAGER_TRANSITION_DEFAULT},
};

esp_err_t result = app_manager_navigate(&request, UINT32_MAX);
```

`app_manager_navigate()` may only be called from a non-UI task. It waits for the
animation, lifecycle and required cleanup to reach a stable result; calling it
on the UI worker returns `ESP_ERR_INVALID_STATE`.

A synchronous timeout follows the mailbox safety semantics:

- if the command has not started, it is cancelled and no callback runs;
- if the command has already started, the call keeps waiting for a stable
  completion but finally returns `ESP_ERR_TIMEOUT` to the caller.

Therefore, once the synchronous API returns, a stack-allocated request may be
destroyed safely even if the actual wait exceeded the specified timeout.

### 8.2 Asynchronous API

```c
static void _navigation_complete(esp_err_t result, void *context)
{
    /* Runs on the UI worker. */
}

app_manager_nav_request_t request =
{
    .operation = APP_MANAGER_NAV_OP_OPEN_PAGE,
    .app_id = "settings",
    .page_id = "power",
};

esp_err_t admitted = app_manager_navigate_async(
                         &request, _navigation_complete, context);
```

`app_manager_navigate_async()` may be called from an ordinary task, an LVGL
event, a navigation completion or a lifecycle callback. The return value only
reports command slot and mailbox admission; the final result after successful
admission is given by the completion on the UI worker. Re-entrant requests from
inside a lifecycle callback enter the same FIFO and never modify the current nav
model recursively.

The fixed command pool capacity is set by
`CONFIG_APP_MANAGER_NAV_COMMAND_CAPACITY` (product baseline 8). When the pool is
full or the mailbox rejects the request, `ESP_ERR_NO_MEM` is returned
immediately and the completion does not run.

## 9. Cleanup Failure and Rollback

A raw handler returns `void`. A failure to release resources in `ONPAUSE` or
`ONSTOP` must be reported:

```c
esp_err_t result = event_bus_unsubscribe(state->subscription);
if (result != ESP_OK)
{
    app_manager_this_page_report_cleanup_error(result);
    return; /* Keep the valid handle and retry later. */
}
state->subscription = EVENT_BUS_SUB_HANDLE_INVALID;
```

The typed ops `pause` and `stop` return `esp_err_t` directly; a missing callback
counts as a successful no-op and must not call
`app_manager_this_page_report_cleanup_error()` to report it again.

The framework records only the first non-`ESP_OK` error reported in the current
callback:

- on a PAUSE failure the page stays active and UNMOUNT/STOP do not continue;
- on a STOP failure the instance, private memory and unreleased handles stay
  with the original owner;
- when an uncommitted target has already RESUMEd, the rollback must first PAUSE
  the target, then UNMOUNT the target and RESUME the source; apps should treat
  this as a normal compensating lifecycle pair;
- when the compensating target PAUSE fails, the target Screen, active resources
  and recovery ownership are retained and the framework must not continue to
  UNMOUNT the target or RESUME the source;
- a STOP failure on back/exit restores the source Page after the target
  compensation succeeds instead of committing half a foreground;
- background cleanup, residence eviction and deinit may run the same cleanup
  again;
- handles must not be cleared early after a release failure, otherwise the
  framework cannot keep the ownership evidence for the business code.

`ONMOUNT/ONUNMOUNT` provide no cleanup error channel. LVGL Screen creation,
deletion or animation start failures are rolled back by presentation/lifecycle
itself. No failure path may lose a Page slot, a Screen or cleanup ownership.

## 10. Screen Suspend, Resume, and Deinit

### 10.1 Configurable Key Bindings and the System Task Switcher

Each logical key (`APP_MANAGER_KEY_HOME`, `APP_MANAGER_KEY_POWER`) has a
single-click, double-click and long-press binding selected from
`app_manager_key_action_t`: `NONE`, `HOME_DEFAULT`, `BACK`, `CONTROL_CENTER`,
`TASK_SWITCHER`, `SCREEN_TOGGLE`, `BRIGHTNESS_UP`, `BRIGHTNESS_DOWN`,
`VOLUME_UP`, `VOLUME_DOWN`, `MUTE_TOGGLE` and `POWER_MENU`. On S3 and P4,
HOME defaults to `HOME_DEFAULT`, `TASK_SWITCHER` and `NONE`
for single, double and long presses. POWER defaults to `SCREEN_TOGGLE`,
`NONE` and `POWER_MENU`, respectively.

Mosaico maps the AI key to logical HOME. Its single, double and long
presses default to `HOME_DEFAULT`, `TASK_SWITCHER` and `POWER_MENU`.
BOOT maps to logical POWER and defaults to `SCREEN_TOGGLE` on single click
and `NONE` on double click and long press. A press on either key wakes the
display and consumes the wake click. Hardware controls the physical POWER
button. The product supports CPU standby. Background wakes return to screen-off and restart the standby
delay. A confirmed wrist raise wakes the display when enabled.

`HOME_DEFAULT` is the contextual HOME single action: when the task switcher is visible it submits
`APP_MANAGER_NAV_SYSTEM_TASK_SWITCHER_SHOW` to toggle it closed (the switcher
sits above an overlaid control center); when the control center is visible it
submits `APP_MANAGER_NAV_SYSTEM_CONTROL_CENTER_SHOW` to toggle it closed and
play the exit animation; otherwise it routes by the active App snapshot:
submit `RUN` to enter the app directory when Home's root page is active,
`OPEN_PAGE(home, root)` on a Home sub-page or another App, and nothing when the
snapshot is unavailable. `BACK` submits `APP_MANAGER_NAV_SYSTEM_BACK` through
the navigation gateway and follows the edge-back rules: it dismisses only the
visible task switcher or control center when a system surface is open, does
nothing while a page modal sheet is active, never leaves Home's root page into
App history, and otherwise submits `APP_MANAGER_NAV_OP_BACK` for the current
App. Key actions are suppressed during an exclusive first-run flow.

The power menu takes over the Sys Layer and holds the display awake. It names
the held key and enables the choices after release. A short
HOME or POWER click dismisses it before execution. Selecting “关机” or “重启”
opens a confirmation. Confirmation pauses the foreground page with normal
save checks, drains queued app-control settings and calls the runtime through
`power_ops`. A failed request restores the page and offers retry.

On Mosaico, migrating v1 or v2 to v3 preserves AI bindings and initializes the
unused POWER row with BOOT defaults. Explicit v3 `NONE` bindings persist.
On S3 and P4, v1 migration replaces POWER long press `NONE` with `POWER_MENU`.
Explicit v2 bindings persist.
Bindings live in one versioned NVS blob under `keymap`, cleared by
`app_manager_factory_reset_persisted_state()`; an invalid version, size or
action byte restores defaults, and a known action whose optional audio
callbacks are unavailable loads as `NONE`. Public access is
`app_manager_key_binding_get()`, `app_manager_key_binding_set()`,
`app_manager_key_binding_reset_defaults()` and
`app_manager_key_action_is_supported()`; setters apply the atomic snapshot
immediately and queue the blob write on the app-control worker. Audio actions
use the optional `app_manager_key_action_ops_t` config field: volume steps by
10 percent through `get_volume`/`set_volume_persisted` (persisted by
`audio_service`) and mute toggles through `get_mute`/`set_mute`. Increasing
at 100% or decreasing at 0% skips the storage request. Each successful
volume change by a shortcut invalidates older editor gestures, even if a
second shortcut returns the volume to the same percentage. Brightness
steps by 10 percent of the usable panel range and persists through the normal
brightness path.

A single and a double click on the same key are disambiguated by app-control
within a 350 ms window only when that key has a non-`NONE` double-click action:
a second click inside the window executes the double-click action, and the
window expiry executes the single-click action; without a double-click action
the single-click action runs immediately. A long press cancels the pending
window before executing its own action. When a long-press action puts the
panel to sleep, the trailing release is consumed without waking the panel.
When POWER wakes a sleeping display, holding it through the long-press
threshold can open `POWER_MENU`. Other wake gestures only restore the display.
Standby preparation and deinit
cancel pending windows. All navigation actions are submitted asynchronously
through the unified navigation gateway after the worker state machine resolves
one action, so the navigation FIFO never contains a preceding command that
could be cancelled. The worker shortens its poll wait by the nearest home or
power window deadline, so delayed single-click latency is at most 350 ms plus
one poll period.

Recent tasks are a system-level interface of App Manager
(`app_manager_task_switcher.c`) and belong to no App or Page: it creates a
full-screen surface on the LVGL Sys Layer; while open, the original foreground
App keeps running and receives no PAUSE/UNMOUNT, and touch is fully taken over
by the switcher — the full-screen root stays CLICKABLE, and no touch reaches
the covered page. Opening copies the MRU task list (including the current task
and `cleanup_pending` state) through
`app_manager_lifecycle_recent_tasks_call()` and shows it immediately. The
heading and task list scroll together, followed by RAM and PSRAM usage.
Names wrap in HEAD, switching to BODY with tighter spacing for
four or more tasks. Each row shows a 52 px icon, a SMALL status (`"前台运行"`,
`"后台运行"` or `"清理待重试"`) and an independent 52 px close button. The current
row has an accent tint and border. An empty list offers `"全部应用"` when the
app directory is registered.

- Tapping a background row restores it via `RUN`. Ordinary navigation hides the
  switcher before execution. A failed switch reopens it with `"切换失败"`.
  The "完成" button, current row, backdrop, HOME and edge back dismiss the
  switcher. Direct dismissal leaves the control-center pull zone ready.
- A drag beyond 10 px suppresses the tap. A horizontal left swipe of at least
  64 px on the row previews `"松开关闭"`; sliding back cancels it. Releasing
  there or tapping the close button submits `EXIT` with `keep_switcher_alive`.
  The list rebuilds at its previous offset, showing `"关闭失败"` on failure.
- The header shows the title and a "完成" button, with a trash icon. Tapping
  the trash icon changes the header to the affected count, `"取消"` and
  `"确认清除"` for three seconds.
  Any other tap cancels confirmation. `CLEAR_ALL` switches to Home and stops
  eligible tasks within one gateway command. Success dismisses the switcher;
  failure shows `"清除失败"` with the remaining tasks.

The switcher creates a hidden root and two paused timers at initialization.
It builds the child widgets on first open and clears the rows on close.
One UI timer defers the selected action with its stable App ID until after
input dispatch. Hiding or rebuilding cancels pending input. During close and
clear a busy surface blocks additional taps. Screen suspend hides the surface
and releases the rows; reopening starts at the top. Deinit releases the timers
and the persistent Sys Layer tree.

The footer refreshes internal RAM and available PSRAM used/total figures and
bars on rebuild and every second while visible. Bars use the warning role at
85% usage. `heap_caps_get_total_size()` counts the internal DMA reserve twice
with PSRAM, so only the internal total subtracts that reserve. Free bytes come
directly from `heap_caps_get_free_size()`.

Recent-task data is provided by `app_manager_get_recent_tasks()`: up to
`APP_MANAGER_MAX_RECENT_TASKS` non-pinned, non-hidden resident Apps in MRU
order, each item carrying the static descriptor (including `display_name` and
`icon_id`), the retained current Page ID, and the `active` and `cleanup_pending`
states. When an App is destroyed (EXIT, eviction, rollback cleanup, deinit) the
lifecycle releases the instance uniformly; when an icon is missing the switcher
falls back to a symbol. A task whose cleanup failed stays in the list marked
`cleanup_pending` and may be retried; an instance in that state is
conservatively hidden from public topology queries
(`app_manager_is_page_present` etc.) while keeping its residence count and
staying in the recent-tasks list, and the next navigation retries its cleanup
before continuing.

Screen suspend plays no animation:

```text
close navigation/system-surface admission and drain admitted commands
disable touch, suspend edge back
fast-forward the current animation and commit the stable target
current PAUSE
load neutral
current UNMOUNT, delete the Page Screen
save the running App count snapshot
snapshot visible system surfaces, then hide them
reject new Screen access and wait for admitted access
pause LVGL adapter
wait for panel IO / DMA fence
commit hardware suspend
```

The surface snapshot is cleared when the hardware suspend commits or when a
successful abort refresh consumes it. If the transaction aborts, the next
successful refresh restores the control center, then the task switcher, then
the charging surface that was visible before the failed suspend, after the
no-touch tail has closed input-owned surfaces. A normal wake keeps the surfaces
closed.

Screen resume likewise plays no animation:

```text
hardware resume_prepare (panel still hidden)
resume LVGL adapter
current MOUNT
load current Screen
current RESUME
refresh and wait for the fence
restore indev, brightness and resume_commit
```

Topology queries during PAUSING, PAUSED and animation are conservative values.
After PAUSED has been entered successfully, `app_manager_get_running_apps()` and
`app_manager_is_all_closed()` use the running-count snapshot saved at pause
time; the remaining active/present queries return `false` or `NULL`.

`app_manager_deinit()` must not be called from the UI worker. The normal order
is:

1. app-control stops producers, unregisters input and cancels standby
   (`app_manager_control_deinit`);
2. edge back stops admission; navigation stops admission, drains commands and
   fast-forwards the last animation;
3. lifecycle enters CLOSED and waits for admitted access to leave;
4. the UI worker deinits, in order, the charging surface, control center, task
   switcher, lifecycle (PAUSE/UNMOUNT/STOP, delete Screens, release runtime
   nodes), the edge back objects and presentation (neutral Screen, barrier,
   completion timer);
5. reset the registry, close the mailbox and release the command pool;
6. pause and fence the LVGL adapter and release themes and fonts (the adapter
   VFS stays mounted);
7. deinit the LVGL adapter;
8. release the resource mappings (mmap assets).

A cleanup failure at any step keeps the corresponding ready/ownership state.
Once the mailbox shutdown call has started, a further `app_manager_deinit()`
retries through `mailbox_shutdown_call` even if the lifecycle stage is already
retired; it never uses a normal `ui_call` after admission has closed. Cold
start, Screen resume and deinit play no page animation.

## 11. Display and PM Cooperation

The app-control task manages display and standby serially:

```text
ACTIVE -> DIM -> SCREEN_OFF -> STANDBY_PREPARING -> STANDBY
   ^        |          |                 |              |
   +--------+----------+-----------------+--------------+
                    user activity / wake
```

POWER, HOME, touch and system wake are merged through generation/pending state.
The standby guard re-checks the local epoch, the canonical display sleep state
and the wake intent at the system commit point; the commit callback only makes
non-blocking atomic records, and the final state is still published after
app-control has reconciled it. When the display is already asleep, a wake
sequence started by a physical key restores the display and its trailing
`UP/CLICK` is not replayed as navigation or screen-off; the next
independent key sequence started on an active display resumes normal semantics.

The brightness register and the LVGL color flush share panel IO. All normal,
temporary, DIM and restore brightness are dispatched synchronously to the UI
worker; BSP panel operations must never be called directly from app-control or
the startup task. Cold-start input/PM admission stays closed after
`app_manager_init()`; `app_manager_startup_commit()` registers physical input
and resets the inactivity epoch at the moment the first screen really becomes
usable. Normal brightness, screen-off and standby delays are persisted by App
Manager itself. The DIM delay is read-only, comes from the NVS key `pm_dim_to`
and defaults to 15 s; there is currently no public DIM setting API. The
synchronous PM setters only accept non-UI worker callers (returning
`ESP_ERR_INVALID_STATE` on the UI worker); the settings pages submit through the
`*_async` post and observe the persisted result through the getters. Factory
reset calls `app_manager_factory_reset_persisted_state()` before initialization
to delete these settings idempotently, and the following initialization restores
the defaults.

Display resume follows `resume_prepare -> adapter resume -> Page MOUNT/RESUME ->
refresh/fence -> resume_commit`. Panel display and physical touch are enabled
only after the complete restore frame has been committed, avoiding stale frames,
touch pass-through and incomplete DMA.

On the ESP32-S3 non-TE display path, App Manager defaults to two 112-row
PSRAM draw buffers (164,864 B total). A full 448-row frame takes four strips.
BSP requests 5 rows (3,680 B) per SPI transaction at queue depth 2. IDF 6.1
rounds the transaction limit to 4,092 B, so up to 8,184 B of pixel data can
occupy internal DMA bounce buffers at once, excluding allocator overhead.
The S3 path uses neither PSRAM direct DMA nor a periodic SPI fence.

ESP-Mosaico uses two 480-row PSRAM draw buffers (921,600 B total) with
direct DMA. LVGL renders only invalidated regions. A full-screen update
fits in a single bitmap submission. The [BSP display port](../bsp/README.md)
uses the panel TE signal to time each submission. While DMA reads one
buffer, LVGL can render into the other. The adapter still releases the
submitted buffer on transfer completion.

With `RGB565_SWAPPED` enabled, ESP32-S3 and ESP32-S31 normally draw in
panel byte order. Opaque snapshots convert to panel order once before
animation. A FADE target stays in native RGB565. On S31 with
`CONFIG_APP_MANAGER_LVGL_PPA_ACCEL` (the default), both FADE snapshots
and the draw buffers use native RGB565 for hardware blending. The adapter
swaps the result for the panel. Completion, early exit and fallback all
restore panel byte order. P4 and the simulator keep native RGB565 draw
buffers.

`CONFIG_APP_MANAGER_DISPLAY_DIAGNOSTICS` enables device measurements during
development. The simulator mirrors the configuration and returns
`ESP_ERR_NOT_SUPPORTED` from the benchmark APIs.
On the device, a low-priority PSRAM-stack task periodically samples adapter FPS,
DMA/internal heap and PSRAM; LVGL display events also record render, flush and
flush-wait, and the panel proxy records commit count, pixels, failures and
synchronous call duration. presentation records animation boundaries only after
`lv_anim_get()` confirms the animation really started, and aggregates per effect
the active duration, the P50/P95/P99/max of the final-flush interval, the count
meeting 33,333 us and the longest run above 41,667 us. Stopping diagnostics
unregisters the display event first, then confirms the task has exited and
releases the PSRAM stack, and only after that may the LVGL adapter be destroyed.
App Manager Kconfig keeps only diagnostics and the display static
resource/feature gates.

`CONFIG_APP_MANAGER_LIFECYCLE_DEBUG_LOG` is off by default. Enable it only when
debugging lifecycle ordering; it uniformly emits INFO traces for
`START/MOUNT/RESUME/PAUSE/UNMOUNT/STOP/NEW_INTENT`. When disabled the compiler
strips the event name table and the log calls, without affecting lifecycle
callbacks, observers or state transitions.

`APP_MANAGER_MSG_COUNT` is the number of lifecycle messages and an array bound,
not a dispatchable message. The old name `APP_MANAGER_MSG_USER_END` is kept only
as a source-compatibility alias and must not be used by new code.

## 12. Application Development Contract

This section describes the current contract for the built-in Apps/Pages in
`layers/apps`. Public types and capacities are defined by
`app_core/include/app_manager_types.h` and `app_core/include/app_manager.h`;
apps do not duplicate capacity, queue or version constants.

### 12.1 Page Models and Definitions

Built-in Pages combine the following models according to their actual resource
ownership:

| Page model | Lifecycle phases | Owned resources |
| --- | --- | --- |
| Static | MOUNT, UNMOUNT | LVGL objects |
| Refresh | MOUNT, RESUME, PAUSE, UNMOUNT | timer, UI subscription |
| Session | START to STOP | retained state, active service sessions |
| Worker | RESUME, PAUSE | page worker, thread-safe snapshot |
| Arguments | START or NEWINTENT, plus the required UI phases | Typed Blob, route data |

A Page definition must set exactly one of `.ops` or `.handler`. Typed ops are
used for ordinary lifecycle phases; the raw handler is retained only as a
compatibility capability that receives `app_manager_msg_type_t` and the route
`user_data` directly and is not the preferred interface for new apps. An app
only implements the ops it actually needs; missing callbacks are successful
no-ops. `STOP` is the final instance cleanup boundary.

Page state holds instance-private state only, and its `memory_size` does not
exceed `APP_MANAGER_PAGE_STATE_BYTES`; large payloads are allocated separately
and are neither placed in Page state nor kept in cross-instance global state. An
immutable Page definition is bound by the static route of its owning App; the
same definition may be referenced explicitly by several Apps, but every instance
owns independent state and a navigation stack. At runtime there is no bare Page
without a route.

### 12.2 Context and Lifecycle Ownership

`app_manager_page_context_t` is valid only during the current ops callback:

- `state` points at the framework-zeroed Page private memory and lasts until a
  successful STOP; START only needs to set invalid handles and other non-zero
  initial values.
- `route_user_data` comes from the immutable route and its storage covers the
  whole firmware runtime.
- `screen` is valid in MOUNT, RESUME, PAUSE and UNMOUNT; it is `NULL` in START
  and STOP; NEWINTENT carries a Screen only when the instance is already
  mounted.
- `arguments` points at the current immutable Typed Blob and can only be read
  during the callback; payload that must be used after the callback is validated
  and copied by the Page.

The phase order, ownership boundaries, and compensating `RESUME -> PAUSE` are
defined in [Page Lifecycle](#6-page-lifecycle).

The ops PAUSE/STOP return `esp_err_t` directly; the raw handler PAUSE/STOP
report the first release error through
`app_manager_this_page_report_cleanup_error()`, and the two channels are never
mixed. On a cleanup failure the instance, resources and valid handles stay with
the original owner and later lifecycle requests may retry. The corresponding
handles are cleared only after PAUSE or STOP succeeds.

### 12.3 Navigation and Arguments

- Ordinary RUN, OPEN_PAGE and BACK are issued by `app_ui_request_*`.
- Custom transitions, Typed Blob or completion use
  `app_manager_navigate_async()`.
- LVGL event callbacks use asynchronous navigation; the UI worker never calls
  the synchronous `app_manager_navigate()`.
- The request, IDs and Typed Blob are copied by value at admission; the
  completion context is not copied.
- Argument pages use an app-private type and payload, validate the blob version,
  type and exact size, and then decode with `memcpy`.
- The target Page must exist in the static route table of the target App.

Weather root, forecast, alerts and alert-detail use typed ops; alert-detail
receives the alert identifier through a Typed Blob and handles NEWINTENT: a
mounted instance refreshes immediately, while a background instance keeps the
copied arguments and refreshes on RESUME. Weather is also the existing reference
for subscription handles, immutable snapshots and PAUSE ownership. The home, app
directory, settings, network settings, clock, recording, level and diagnostics
pages all follow the same typed ops convention.

### 12.4 Concurrency and Resource Boundaries

- The UI worker performs no file, audio, network parsing or blocking hardware
  operations.
- Page workers update the UI only through thread-safe snapshots or the UI
  dispatcher, and stop synchronously before PAUSE returns.
- A UI subscription does not guarantee that the publisher has stopped; keep the
  handle when unsubscribe fails.
- LVGL pointers are dereferenced only in the mounted lifecycle, and animation
  callbacks modify only this Page's Screen.
- Apps do not create a second LVGL task, tick or Screen manager, and do not
  obtain display ownership by bypassing App Manager.

### 12.5 Verification Boundary

The App Manager host tests cover registry, lifecycle, ops/raw mutual exclusion,
context, arguments and PAUSE/STOP failure retry. App and cross-layer host tests
cover the Screen, object, timer, subscription, worker and snapshot baselines of
the real Pages. The relevant commands and sanitizer configurations are in
section 14.

Host tests do not prove on-device display, touch, DMA, RF, power or performance;
those results are confirmed only by the corresponding board tests and resource
observations.

## 13. Initialization Configuration

The fields of `app_manager_config_t` directly relevant to 0.7.1 navigation:

| Field | Meaning |
| --- | --- |
| `resident_policy` | Reject at full capacity or evict the oldest background App |
| `app_forward_transition` | Default App forward animation |
| `app_back_transition` | Default App back animation |
| `page_forward_transition` | Default Page forward animation |
| `page_back_transition` | Default Page back animation |
| `control_center_ops` | Optional; control center service bridge, a NULL callback hides the tile or row it would serve |
| `power_ops` | Optional runtime hooks for shutdown availability, recording status, action admission and progress |
| `key_action_ops` | Optional; audio callbacks for configurable key volume/mute actions; missing callbacks make those actions unsupported |
| `standby_supported` | True only when the product supports CPU standby; false exposes screen-off only |
| `font_sizes` / `font_count` | When non-NULL, they must be `APP_THEME_FONT_MAX` (7) entries in role order; the same applies to `font_count` |
| `max_resident_apps` | Residence limit; 0 uses `CONFIG_APP_MANAGER_MAX_RESIDENT_APPS`, and larger values are rejected |
| `control_task_priority` | app-control worker priority, must be in `[1, configMAX_PRIORITIES)` |

The remaining required fields provide display/touch, fonts and the resource
drive letter, as well as `screen_ops` and `input_ops`. `standby_ops` is optional:
when `standby_supported` is true both request and cancel callbacks are required;
when false every standby callback must be NULL and the product exposes
screen-off only. The suspend/resume_prepare of `screen_ops` run on app-control,
while set_brightness/set_brightness_temp/resume_commit are dispatched to the UI
worker. The configuration structure is read by the initialization path and the
hardware operation table is copied into an internal owner. Edge back adds no
configuration field; it is enabled by default after initialization, and the
public switch API is called when it must be disabled at runtime.

Recommended startup order:

```text
BSP / system PM ready
app_manager_init (input/PM admission closed)
register UI dispatcher with event bus
start power service
start connectivity services
navigate START_EXCLUSIVE SETUP (pending wizard) or RUN HOME
app_manager_display_commit_initial (show panel, keep indev closed)
app_manager_startup_commit (open touch, key, and PM admission)
```

`main/app_runtime.c` initializes the connectivity services before the first
frame is committed; the panel stays off until display_commit_initial, so
connectivity service initialization counts toward the hidden time before the
first frame. Products with radio and Setup start the exclusive wizard while
onboarding is pending. During this flow, Home shortcuts, root back, task
switcher and control center cannot leave or cover the wizard. Subpage back
remains available. Returning through `FINISH_EXCLUSIVE` removes Setup from
history; a failed transition keeps the wizard active. A normal launch from
Settings does not claim exclusivity.

`app_manager_pm_hold_display(duration_ms)` postpones automatic dim and off
without changing the configured timeout. A positive value holds for that many
milliseconds, zero releases the hold, and `APP_MANAGER_PM_HOLD_UNTIL_RELEASE`
holds until an explicit zero release (shutdown also clears the hold). The
foreground page releases the hold with zero on pause. Explicit screen-off still
works.

## 14. Tests and Verification

app-core host suite:

```sh
cmake -S layers/app_manager/app_core/tests/host \
      -B /tmp/mt-app-core -G Ninja
cmake --build /tmp/mt-app-core
ctest --test-dir /tmp/mt-app-core --output-on-failure
```

The suite includes `mailbox`, `navigation`, `registry`, `nav_model`, `lifecycle`
(including the debug-log variant), `persistence`, `control`, `adapter`
(including height and OS combination variants) and `display_diagnostics`
(including enabled/disabled and single-task/no-OS variants). The
navigation/lifecycle tests cover edge back epoch admission, conditional BACK,
the concurrent FIFO and the stable back-target; Sys Layer objects, geometry
recognition and cross-layer resource cleanup are covered by the cross-layer
suite below. ASan/UBSan and TSan use:

```sh
cmake -S layers/app_manager/app_core/tests/host \
      -B /tmp/mt-app-core-asan -G Ninja \
      -DAPP_MANAGER_SANITIZER=address
cmake --build /tmp/mt-app-core-asan
ctest --test-dir /tmp/mt-app-core-asan --output-on-failure

cmake -S layers/app_manager/app_core/tests/host \
      -B /tmp/mt-app-core-tsan -G Ninja \
      -DAPP_MANAGER_SANITIZER=thread
cmake --build /tmp/mt-app-core-tsan
ctest --test-dir /tmp/mt-app-core-tsan --output-on-failure
```

App, main and cross-layer suites:

```sh
cmake -S layers/apps/tests/host -B /tmp/mt-apps -G Ninja
cmake --build /tmp/mt-apps
ctest --test-dir /tmp/mt-apps --output-on-failure

cmake -S main/tests/host -B /tmp/mt-main -G Ninja
cmake --build /tmp/mt-main
ctest --test-dir /tmp/mt-main --output-on-failure

cmake -S tests/integration -B /tmp/mt-integration -G Ninja
cmake --build /tmp/mt-integration
ctest --test-dir /tmp/mt-integration --output-on-failure
```

The corresponding sanitizer cache variables are `APPS_SANITIZER`,
`MAIN_HOST_SANITIZER` and `CROSS_LAYER_SANITIZER`, again taking `address` or
`thread`. The cross-layer `presentation` tests cover the 14 effects, snapshot
start/middle/completion, native fallback, immediate completion, the touch
barrier and fast-forward; `cross_layer` covers real app App/Page forward and
back, Screen pause/resume, cleanup rollback and Sys Layer edge gestures. Besides
the navigation result, gesture assertions should also check that exactly one
Page Screen exists at stability, that the overlay/Image of an ordinary
non-`NONE` transition is released after completion, that no snapshot is created
during `PENDING`, that the Page Screen does not change with `PENDING`, that
the Canvas stays `64x144`, that the indicator Y anchor is fixed, that the left
and right arcs mirror each other, and that the indicator, timers, subscriptions
and active sessions return to the baseline after cancellation or completion. A8
buffer tests should additionally sample depth and edge alpha at the top,
quarter, middle and bottom to verify the Q15 curve and the 1 px antialiasing; on
a 368 px wide screen, check the 29 px edge start region and the 55 px commit
distance, and separately check that the left X is `-64/-26/0` and the right X is
`368/330/304` (the middle values correspond to inward=33); the left start at
`x=28` and no start at `x=29`, the right start at `x=339` and no start at
`x=338`, and the commit boundary should cover inward displacements `54/55`. Also
confirm that a slight diagonal swipe locks the horizontal direction, that an
obvious vertical or outward movement is cancelled, and that the arrow is hidden
before the threshold, visible after ARMED and hidden again after a hysteresis
retraction.

The control center navigation system command
(`APP_MANAGER_NAV_SYSTEM_CONTROL_CENTER_SHOW`) is covered by a stub in the
app-core host suite. The Sys Layer surface and pointer read callback pull path
are compiled as real modules in the cross-layer suite, and `sim.control_center`
provides deterministic open/close and visibility queries.

The pre-commit checklist follows the root repository `AGENTS.md` and
`doc/code-style.md` §8.2; this section adds no separate gate. C/C++ files run
AStyle as described in `doc/code-style.md`. Display and lifecycle changes still
need on-device loop verification:

- App/Page bidirectional switching at least 100 times, with no blank frames and
  no touch pass-through;
- at least 100 commits and cancellations on the left and right edges
  respectively, with no false navigation on Home's root page, no-target, sleep
  or animation preemption;
- while dragging, the Sys Layer Canvas only translates horizontally from
  off-screen, with fixed size, contour, opacity and Y anchor; the arrow is
  visible only in ARMED and the Page Screen stays still until the release
  commit;
- average animation frame rate of at least 25 FPS;
- no growth in Screens, LVGL objects, timers, subscriptions and active sessions;
- no panel IO, DMA or fence errors;
- record internal RAM/PSRAM low-water marks and ROM/RAM deltas; newly added
  internal BSS must not exceed 10 KiB, and the gesture A8 buffer lives in PSRAM
  and does not count toward that budget.

## 15. Explicit Boundaries

0.7.1 does not include:

- dynamic Apps, provider plugin ABI, runtime Page mounting, bare handler
  creation or scripted apps;
- real-time finger-following Page Screen back or custom ZOOM; edge dragging only
  updates the Sys Layer indicator, and only after the release commit does the
  ordinary Page/App back animation decide whether to create a full-resolution
  snapshot;
- static indicator images, LVGL Vector or ThorVG; the arc is generated
  programmatically only by the fixed A8 Canvas;
- a popup/overlay manager; the system task switcher is an App Manager-owned Sys
  Layer interface that is not part of a business overlay framework, and business
  apps must not create or reuse that surface;
- multiple app-manager instances;
- local modifications to ESP-IDF, LVGL or `managed_components/`.

## 16. Recommended Reading Order

1. `app_core/include/app_manager_types.h`
2. `app_core/include/app_manager.h`
3. `app_core/src/app_manager_navigation.c`
4. `app_core/src/app_manager_nav_model.c`
5. `app_core/src/app_manager_lifecycle.c`
6. `app_core/src/app_manager_presentation.c`
7. `app_core/src/app_manager_back_gesture.c`
8. `app_core/src/app_manager_builtin.c`
9. `app_core/src/app_manager_lvgl_adapter.c`
10. `app_core/tests/host/`
11. `tests/integration/test_cross_layer.c`

## 17. License

This module is released under the [MIT License](LICENSE).
