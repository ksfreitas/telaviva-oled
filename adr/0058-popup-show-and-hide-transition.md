# ADR-0058: Open and close the popup with a short transition

**Status:** Accepted
**Date:** 2026-12-26
**Feature:** popup-transition
**Spec:** [Archived spec](../specs/archived/popup-transition/spec.md)

## Context

The Windows flyout appeared and disappeared in one frame. The macOS popover animated by the system default, and the app did not read Reduce Motion for it. The owner asked for the same transition as the popup of the sibling app `vitalis` (its ADR 0023): the system animation on macOS and an opacity fade on Windows.

## Decision

1. **macOS keeps the system popover animation.** `NSPopover.animates` is set from Reduce Motion before the popover is shown and again in `popoverShouldClose`, which every close passes.
2. **The Windows flyout fades as a whole window.** It has `WS_EX_LAYERED`, and `SetLayeredWindowAttributes` sets its opacity, so backdrop, frame and content fade together: 150 ms in, 100 ms out, linear, with no movement. A 16 ms `DispatcherQueueTimer` runs only during a fade, and progress comes from a monotonic clock.
3. **The event decides the transition on Windows.** Opening from the tray icon fades in. A click outside, Esc and the opening of Settings fade out. The opening of the icon menu hides the flyout at once, so that two light-dismiss surfaces never overlap. A show during a fade out continues from the current opacity.
4. **A fading flyout takes no clicks.** It has `WS_EX_TRANSPARENT` until it is hidden.
5. **The system setting is read at each show and hide.** Vitalis and TelaViva have no setting of their own for the transition.

## Alternatives Considered

- **A XAML `Storyboard` on the root element,** as in the on-screen indicator. It fades only the content and leaves the acrylic and the frame.
- **`AnimateWindow`.** It blocks the UI thread.
- **Movement or growth from the icon.** The reference does not do it on Windows.

## Consequences

- After Esc the flyout keeps the keyboard for up to 100 ms more.
- The flyout reports itself hidden when the fade ends, so the pending protection brightness is written up to 100 ms later.
- The click behavior of the tray icon does not change: a click while the flyout is open shows it again.
- Verified on 2026-12-26 on one PC (Windows 11, 125 % scale, dark theme, transparency effects on), by applying the opacity from outside to the running 0.1.9 flyout: acrylic, content, corners and border follow the opacity, the window looks unchanged at full opacity, and clicks pass through a transparent one.
