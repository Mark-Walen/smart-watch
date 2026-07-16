The Apple Watch app lifecycle is **quite different from iOS**. A watch app is expected to be **short-lived**, **event-driven**, and **state-restorable**. You should assume your app can be suspended or terminated almost anytime.

For your **LVGL smartwatch UI**, Apple's lifecycle is actually a very good reference because it is optimized for low power.

---

# Overall Lifecycle

```
                Install
                   │
                   ▼
            App not running
                   │
      User taps app / complication
                   │
                   ▼
        Launch (cold start)
                   │
      applicationDidFinishLaunching
                   │
      Scene becomes active
                   │
                   ▼
             Running (Foreground)
                   │
      User interacting
                   │
        Timer/Animation
                   │
         Digital Crown
                   │
        Bluetooth/WiFi updates
                   │
                   ▼
        Scene resign active
                   │
                   ▼
            Background
                   │
       Small amount of work
                   │
                   ▼
             Suspended
                   │
                   ▼
            Terminated
```

Unlike iPhone:

* no "keep running forever"
* background time is extremely limited
* Apple expects restoration rather than persistence

---

# Detailed States

## 1. Not Running

Nothing exists.

```
RAM
+-----------------+
|                 |
+-----------------+
```

Launch triggers:

* User taps app
* Notification
* Complication
* Workout
* Background refresh

---

## 2. Launching

System loads executable.

Creates:

```
App
Scene
Window
View hierarchy
```

Equivalent to

```
main()
UIApplicationMain()
```

---

## 3. Active

Main UI.

Everything works.

```
Touch
Digital Crown
Animation
LVGL timer
Bluetooth callback
```

CPU allowed.

Screen on.

---

## 4. Inactive

Very short.

Examples:

Incoming notification.

Wrist moving.

Control Center opening.

No user interaction.

---

## 5. Background

Screen off.

App no longer visible.

Can only perform specific tasks.

Examples

* save state
* finish network request
* process health data
* receive bluetooth event

Very limited runtime.

---

## 6. Suspended

Nothing executes.

```
CPU = stopped

RAM still exists
```

No timers.

No animation.

No rendering.

---

## 7. Terminated

Memory reclaimed.

Everything gone.

Next launch is cold launch.

---

# watchOS Scene Lifecycle

Modern watchOS uses scenes.

Typical callbacks:

```
Scene Phase

inactive

↓

active

↓

inactive

↓

background
```

SwiftUI

```swift
@Environment(\.scenePhase)
```

Changes

```
.active
.inactive
.background
```

---

# Wrist Events

Apple Watch has another important lifecycle.

## Screen turns on

```
Wake

↓

Become Active

↓

Render UI
```

## Screen turns off

```
Resign Active

↓

Background

↓

Suspend
```

Most apps disappear within seconds.

---

# Always-On Display (AOD)

Series 5+

Instead of

```
Screen OFF
```

System enters

```
Active

↓

Always On
```

Characteristics

* 1 Hz refresh
* no animations
* reduced colors
* simplified UI

Apple recommends a different UI.

---

# Complication Lifecycle

Complication is independent.

```
Background refresh

↓

Generate timeline

↓

System caches

↓

Displayed later
```

Your app is not running continuously.

---

# Notification Lifecycle

```
Notification arrives

↓

System wakes extension

↓

Generate notification UI

↓

Sleep again
```

Very short execution.

---

# Workout Lifecycle

Workout apps are special.

```
Launch

↓

Foreground

↓

Workout Session

↓

Long-running

↓

Background allowed

↓

Finish
```

Workout apps receive far more execution time.

---

# Dock/Favorites

When app is in Dock

```
Suspended

↓

Quick resume

↓

Foreground
```

Apple keeps snapshot.

Launch appears instant.

---

# State Restoration

Apple expects:

```
Terminate

↓

Launch

↓

Restore navigation

↓

Restore scroll position

↓

Restore selected item

↓

Continue
```

User shouldn't notice restart.

---

# Recommended Architecture (Apple)

Instead of

```
App owns everything
```

Apple prefers

```
App
 ├── Model
 ├── View
 ├── Controller
 └── State Restoration
```

UI is disposable.

State is persistent.

---

# Applying This to Your LVGL Smartwatch

Given your project (Zephyr + LVGL, Apple Watch-inspired UI), a similar lifecycle maps well:

```
BOOT
 │
 ▼
INIT
 │
 ▼
HOME_ACTIVE
 │
 ├── Notification Center
 ├── Music
 ├── Movement
 ├── Ebook
 ├── Remote AI
 └── Settings
 │
 ▼
SCREEN_DIM
 │
 ▼
SCREEN_OFF
 │
 ▼
SUSPEND_UI
 │
 ▼
DEEP_SLEEP
 │
Wakeup (button, touch, wrist raise)
 │
 ▼
RESTORE_UI_STATE
 │
 ▼
HOME_ACTIVE
```

A useful design is to separate **system lifecycle** from **application lifecycle**:

### System lifecycle

* Boot
* Initialize drivers
* Start services (Bluetooth, Wi-Fi, sensors)
* Enter active mode
* Dim display
* Turn display off
* Enter low-power or deep sleep
* Wake and restore

### Application lifecycle

Each app can follow a simple state machine:

```
CREATED
    │
    ▼
RESUMED
    │
    ▼
ACTIVE
    │
    ▼
PAUSED
    │
    ▼
STOPPED
    │
    ▼
DESTROYED
```

This separation keeps system power management independent from app behavior. For an Apple Watch–style experience, apps should avoid owning long-lived resources directly; instead, they should save lightweight state (such as navigation position or playback state) so they can be recreated quickly after suspension or termination. This approach also fits well with LVGL, where screens and widgets can be rebuilt from saved application state rather than kept alive indefinitely.
