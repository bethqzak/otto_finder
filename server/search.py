"""Search strategy.

The board is a sensor and a pair of legs. It sends a frame, we send back one
word telling it what to do next. All the tuning lives here so changing the
behaviour never means reflashing.

Sessions are held in memory. Restarting uvicorn forgets every hunt in progress,
which is fine — a hunt is a few minutes at most and the board starts a new one
by asking for a new session.
"""

from __future__ import annotations

import time
from typing import Any

# --- tunables ------------------------------------------------------------
# Otto.turn(1, 1000, dir) swings roughly 12-18 degrees depending on the floor
# (the board turns one gait cycle per command - see doMove in finder.cpp).
# Two dozen of them is about a full circle, so that many fruitless turns means
# we've looked everywhere from here.
SWEEP_LIMIT = 24

# Walking towards something we can see. Otto.walk(2, 1000) covers a few
# centimetres, so this is a generous cap that only trips if the object is
# across a hall or the box is following something that isn't really there.
FORWARD_LIMIT = 25

# When the box is this tall relative to the frame, we're standing over it.
# Height rather than area: a wide flat object stays wide from any distance,
# but it only gets tall as you close in.
ARRIVED_HEIGHT = 0.55

# Sessions older than this are dropped on the next request. Cheap housekeeping
# so a board that walks off mid-hunt doesn't leak.
SESSION_TTL_S = 900.0

TURN_LEFT = "turn_left"
TURN_RIGHT = "turn_right"
FORWARD = "forward"
ARRIVED = "arrived"
GIVE_UP = "give_up"

_sessions: dict[str, dict[str, Any]] = {}


def new_session(name: str) -> dict[str, Any]:
    """A fresh hunt. Wipes anything already under that name."""
    state = {
        "object": None,
        "turns": 0,  # consecutive turns since we last saw the thing
        "steps": 0,  # forward steps taken
        "calls": 0,  # frames analysed, for the log
        "done": None,  # sticky once the hunt ends
        "touched": time.monotonic(),
    }
    _sessions[name] = state
    return state


def get_session(name: str) -> dict[str, Any]:
    """Existing hunt, or a new one. Sweeps expired sessions on the way past."""
    now = time.monotonic()
    for key, state in list(_sessions.items()):
        if now - state["touched"] > SESSION_TTL_S:
            del _sessions[key]

    state = _sessions.get(name)
    if state is None:
        state = new_session(name)
    state["touched"] = now
    return state


def box_height_fraction(result: dict[str, Any]) -> float:
    """How much of the frame's height the box covers, 0 to 1."""
    pixels, frame = result.get("pixels"), result.get("frame_size")
    if not pixels or not frame:
        return 0.0
    height = frame[1]
    if not height:
        return 0.0
    return (pixels["ymax"] - pixels["ymin"]) / height


def decide(result: dict[str, Any], state: dict[str, Any]) -> str:
    """One locate result plus the hunt so far, in. One movement command, out.

    Mutates the session's counters, so call it exactly once per frame.
    """
    if state["done"]:
        return state["done"]

    state["calls"] += 1

    if not result.get("found"):
        # Nothing in this frame. Keep sweeping the same way — turning back and
        # forth would re-search ground we've already covered.
        state["turns"] += 1
        if state["turns"] >= SWEEP_LIMIT:
            state["done"] = GIVE_UP
            return GIVE_UP
        return TURN_LEFT

    # Seen it. The sweep counter resets, so a glimpse buys a whole new circle
    # if we lose it again.
    state["turns"] = 0

    if box_height_fraction(result) >= ARRIVED_HEIGHT:
        state["done"] = ARRIVED
        return ARRIVED

    zone = result.get("zone")
    if zone == "left":
        return TURN_LEFT
    if zone == "right":
        return TURN_RIGHT

    # Centred. Walk at it.
    state["steps"] += 1
    if state["steps"] >= FORWARD_LIMIT:
        # Close enough should have tripped ARRIVED_HEIGHT by now. It hasn't, so
        # either the box is wrong or the object is behind something.
        state["done"] = GIVE_UP
        return GIVE_UP
    return FORWARD
