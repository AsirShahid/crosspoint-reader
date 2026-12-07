#pragma once

#include <cstdint>

// Two-button shortcuts: Power held with a side button. Pure state, so the press and release orders
// can be tested on a host (test/test_button_combo_input.py). Actions are opaque numbers; 0 means the
// shortcut is not assigned, and such a pair of buttons is left alone.
class ButtonComboInput {
 public:
  // How long a finished shortcut waits for its side button to come up after Power.
  static constexpr uint32_t SIDE_RELEASE_WAIT_MS = 2000;

  struct Frame {
    bool power = false;  // held now
    bool up = false;
    bool down = false;
    bool released = false;  // Power or a side button was released in this frame
  };

  struct Result {
    bool active = false;   // a shortcut owns the buttons: power-button gestures must be discarded
    bool swallow = false;  // nothing else may act on this frame's input
    uint8_t started = 0;   // set in the frame a shortcut begins: its action
    uint8_t finished = 0;  // set in the frame its buttons are up again: the same action
  };

  Result update(const uint32_t now, const Frame& frame, const uint8_t upAction, const uint8_t downAction) {
    Result result;
    uint8_t held = 0;
    if (frame.power) {
      if (frame.down && downAction != 0) {
        held = downAction;
      } else if (frame.up && upAction != 0) {
        held = upAction;
      }
    }
    if (held != 0) {
      result.active = result.swallow = true;
      active = true;
      powerUp = false;
      // One action per press of Power: pressing the side button again while Power stays down, or
      // sliding to the other side button, does not start a second one.
      if (buttonsReleased) {
        buttonsReleased = false;
        action = held;
        result.started = held;
      }
      return result;
    }
    if (!active) return result;

    result.active = true;
    if (frame.power) {
      result.swallow = true;
      return result;
    }
    // Power is up. Give the side button a moment to follow and swallow its release, so letting go
    // does not also turn a page. Bounded, so a side button that stays down cannot hold the loop.
    if (!powerUp) {
      powerUp = true;
      powerUpAt = now;
    }
    if ((frame.up || frame.down) && now - powerUpAt < SIDE_RELEASE_WAIT_MS) {
      result.swallow = true;
      return result;
    }
    buttonsReleased = true;
    active = false;
    powerUp = false;
    result.finished = action;
    action = 0;
    result.swallow = frame.released;
    return result;
  }

 private:
  bool buttonsReleased = true;
  bool active = false;
  bool powerUp = false;
  uint32_t powerUpAt = 0;
  uint8_t action = 0;
};
