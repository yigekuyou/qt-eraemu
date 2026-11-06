# Input Delivery H1/H3 Specification

This specification follows the private fork tree `emuera.em/` (not the original `Emuera/` tree):
`emuera.em/Emuera/UI/Framework/Forms/MainWindow.cs:633-694` and `:1154-1167`.

## H1: blank click cancels the timeout only

For a mouse-enabled input wait, a click that does not hit a button must invalidate the
current timed wait. The state machine increments its wait generation and clears any
frame-gated pending timer. An already-created timer callback may still be invoked by a
fake timer or by Qt, but its generation check must make it a no-op.

The blank click still follows the fork's input semantics: it writes `RESULT:1` and
`RESULT:2`, and a string wait submits an empty string. An integer wait must remain
waiting when the empty string cannot be parsed. Blank click cancellation must not
implicitly submit a value or resume the script.

## H3: modifier state belongs to the wait interval

`ConsoleBackend` resets modifier state when `notifyInputRequested` starts a wait.
A key-down event during that wait records the event's Qt modifier mask; a key-up event
clears it. A button click uses the recorded state, converted with `KeyMap::emuModifierBits`,
not the mouse event's modifier mask. If no key-down occurred during the wait, the button
branch does not write `RESULT:2`, preserving its prior value.

Therefore:

- Ctrl down after the wait starts, then button click: `RESULT:2` includes `0x20000`.
- Ctrl held before the wait starts, with no key-down during the wait: `RESULT:2` is untouched.

The mouse event's modifier mask remains the source for the blank-click branch, matching
the fork's `Control.ModifierKeys` behavior at `MainWindow.cs:684-690`.

## Verification evidence

The red-to-green regression cases are explicit in the C++ test sources:

- **H1 `test_input`: `H1) 鼠标空白点击取消限时等待（只取消，不自动提交）`**. Red before the fix because the stale fake timer callback could still deliver the timed default; green after `ConsoleBackend::clickAt` emits `timedWaitCancelRequested` and `SystemStateMachine::cancelTimedWait` invalidates the wait generation. The adjacent **`H1 顺序回归`** case proves cancellation happens before a string blank-click handler can arm a replacement timer.
- **H3 `test_console_backend`: the two checks beginning `H3：等待开始后按下 Ctrl` and `H3：等待前按住 Ctrl`**. Red before the fix because `clickAt` used the mouse event modifier mask; green after `notifyInputRequested`, `notifyKeyDown`, `notifyKeyUp`, and the button branch use the wait-period state. The first check requires `KeyMap::EmuControl` (`2^17`), while the second preserves the old `RESULT:2` value.

Production key-event wiring is in `EraEngine::eventFilter` under `src/eraengine/**`, so the allowed-scope rule is preserved without modifying `src/qml/**`.
