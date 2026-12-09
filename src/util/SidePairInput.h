#pragma once

#include <cstdint>

// FORK CHANGE: the two side buttons held together as one shortcut (Settings > Controls > Side buttons). Pure
// state, so the press and release orders can be tested on a host (test/test_side_pair_input.py). The action is
// an opaque number; 0 means the shortcut is not assigned, and the buttons are then left alone entirely.
//
// A side button turns a page on its press (the default long-press setting) or on its release. A pair pressed by
// two thumbs never lands in the same instant, so the first press would turn a page before the second arrived.
// While the shortcut is assigned, a lone side press is therefore held back for up to PAIR_WAIT_MS: if the other
// button joins, the press is dropped and the pair takes over; if not, it is handed on as a normal press.
class SidePairInput {
 public:
  // How long a lone side press waits for the other button before it is handed on.
  static constexpr uint32_t PAIR_WAIT_MS = 60;
  // How long both must be held before the shortcut acts.
  static constexpr uint32_t PAIR_HOLD_MS = 500;
  // After the pair ends, how long a button still down keeps being swallowed, so letting go of it does not turn a
  // page. Bounded, so a button that stays down cannot hold the loop.
  static constexpr uint32_t RELEASE_WAIT_MS = 2000;

  struct Frame {
    bool power = false;  // held now
    bool up = false;     // held now
    bool down = false;
    bool upPressed = false;  // pressed in this frame
    bool downPressed = false;
    bool released = false;  // a side button was released in this frame
  };

  struct Result {
    bool maskUpPress = false;  // hide this frame's press of the upper button from the screens
    bool maskDownPress = false;
    bool deliverUpPress = false;  // hand a held-back press of the upper button on in this frame
    bool deliverDownPress = false;
    bool swallow = false;  // the pair owns the buttons: nothing else may act on this frame's input
    uint8_t started = 0;   // set in the frame both have been held PAIR_HOLD_MS: the action
    uint8_t finished = 0;  // set in the frame a started pair is let go: the same action
  };

  Result update(const uint32_t now, const Frame& f, const uint8_t action) {
    Result r;
    if (state == State::Idle && (action == 0 || f.power)) return r;  // not ours: leave every edge alone

    switch (state) {
      case State::Idle:
        if (f.up && f.down) return beginPair(now, f, r);
        if (f.upPressed) {
          state = State::Pending;
          pendingUp = true;
          pendingAt = now;
          r.maskUpPress = true;
        } else if (f.downPressed) {
          state = State::Pending;
          pendingUp = false;
          pendingAt = now;
          r.maskDownPress = true;
        }
        return r;

      case State::Pending: {
        const bool other = pendingUp ? f.down : f.up;
        if (other) {
          // The partner arrived in time: the held-back press never reaches a screen.
          return beginPair(now, f, r);
        }
        const bool stillDown = pendingUp ? f.up : f.down;
        if (!stillDown || f.power || action == 0 || now - pendingAt >= PAIR_WAIT_MS) {
          // A lone press after all (or Power took over): hand it on, a little late.
          (pendingUp ? r.deliverUpPress : r.deliverDownPress) = true;
          state = State::Idle;
        }
        return r;
      }

      case State::Pair:
        r.maskUpPress = f.upPressed;
        r.maskDownPress = f.downPressed;
        r.swallow = true;
        if (f.up && f.down) {
          if (!pairStarted && now - pairAt >= PAIR_HOLD_MS) {
            pairStarted = true;
            pairAction = action;
            r.started = action;
          }
          return r;
        }
        // One of them is up: the pair is over. Let go before the hold time, it does nothing.
        if (pairStarted) r.finished = pairAction;
        state = State::Draining;
        drainAt = now;
        return drain(now, f, r);

      case State::Draining:
        r.maskUpPress = f.upPressed;
        r.maskDownPress = f.downPressed;
        return drain(now, f, r);
    }
    return r;
  }

 private:
  enum class State : uint8_t { Idle, Pending, Pair, Draining };

  Result& beginPair(const uint32_t now, const Frame& f, Result& r) {
    state = State::Pair;
    pairAt = now;
    pairStarted = false;
    pairAction = 0;
    r.maskUpPress = f.upPressed;
    r.maskDownPress = f.downPressed;
    r.swallow = true;
    return r;
  }

  Result& drain(const uint32_t now, const Frame& f, Result& r) {
    if ((f.up || f.down) && now - drainAt < RELEASE_WAIT_MS) {
      r.swallow = true;
      return r;
    }
    state = State::Idle;
    pairStarted = false;
    pairAction = 0;
    // The frame the last button comes up in is still the pair's.
    r.swallow = r.swallow || f.released;
    return r;
  }

  State state = State::Idle;
  bool pendingUp = false;
  bool pairStarted = false;
  uint8_t pairAction = 0;
  uint32_t pendingAt = 0;
  uint32_t pairAt = 0;
  uint32_t drainAt = 0;
};
