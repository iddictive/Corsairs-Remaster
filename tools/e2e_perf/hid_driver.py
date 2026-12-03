"""Pure-stdlib macOS HID input driver (CoreGraphics CGEventPost + osascript) with dry-run support."""

from __future__ import annotations

import ctypes
import ctypes.util
import subprocess
import time
from dataclasses import dataclass, field
from typing import Any, Sequence

# macOS virtual keycodes (Carbon HIToolbox Events.h)
KEYCODES: dict[str, int] = {
    "A": 0x00,
    "S": 0x01,
    "D": 0x02,
    "W": 0x0D,
    "RETURN": 0x24,
    "TAB": 0x30,
    "SPACE": 0x31,
    "ESC": 0x35,
    "LEFT": 0x7B,
    "RIGHT": 0x7C,
    "DOWN": 0x7D,
    "UP": 0x7E,
}

# CGEvent constants
_kCGHIDEventTap = 0
_kCGEventLeftMouseDown = 1
_kCGEventLeftMouseUp = 2
_kCGMouseButtonLeft = 0


class _CGPoint(ctypes.Structure):
    _fields_ = [("x", ctypes.c_double), ("y", ctypes.c_double)]


def _load_coregraphics() -> tuple[Any, Any] | tuple[None, None]:
    cg_path = ctypes.util.find_library("CoreGraphics")
    cf_path = ctypes.util.find_library("CoreFoundation")
    if not cg_path or not cf_path:
        return None, None
    cg = ctypes.CDLL(cg_path)
    cf = ctypes.CDLL(cf_path)

    cg.CGEventCreateKeyboardEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint16, ctypes.c_bool]
    cg.CGEventCreateKeyboardEvent.restype = ctypes.c_void_p

    cg.CGEventCreateMouseEvent.argtypes = [
        ctypes.c_void_p,
        ctypes.c_uint32,
        _CGPoint,
        ctypes.c_uint32,
    ]
    cg.CGEventCreateMouseEvent.restype = ctypes.c_void_p

    cg.CGEventPost.argtypes = [ctypes.c_uint32, ctypes.c_void_p]
    cg.CGEventPost.restype = None

    cf.CFRelease.argtypes = [ctypes.c_void_p]
    cf.CFRelease.restype = None
    return cg, cf


def activate_app(pid: int | None = None, app_name: str = "metal-engine", dry_run: bool = False) -> bool:
    """Bring the target process window frontmost via osascript."""
    if dry_run:
        return True
    if pid is not None:
        script = (
            'tell application "System Events"\n'
            f'  set procs to every process whose unix id is {int(pid)}\n'
            '  if (count of procs) > 0 then set frontmost of item 1 of procs to true\n'
            "end tell"
        )
    else:
        safe_name = app_name.replace('"', "")
        script = (
            'tell application "System Events"\n'
            f'  set procs to every process whose name is "{safe_name}"\n'
            '  if (count of procs) > 0 then set frontmost of item 1 of procs to true\n'
            "end tell"
        )
    try:
        res = subprocess.run(
            ["/usr/bin/osascript", "-e", script],
            capture_output=True,
            text=True,
            timeout=5,
            check=False,
        )
        return res.returncode == 0
    except (OSError, subprocess.SubprocessError):
        return False


@dataclass
class HidEventRecord:
    kind: str
    target: str
    state: str
    duration_s: float = 0.0


@dataclass
class HidDriver:
    """Thread-safe/exception-safe HID driver with guaranteed key-up cleanup."""

    dry_run: bool = False
    events_log: list[HidEventRecord] = field(default_factory=list)
    _held_keys: set[str] = field(default_factory=set)
    _left_mouse_held: bool = False
    _cg: Any = field(default=None, init=False, repr=False)
    _cf: Any = field(default=None, init=False, repr=False)

    def __post_init__(self) -> None:
        if not self.dry_run:
            self._cg, self._cf = _load_coregraphics()
            if self._cg is None or self._cf is None:
                raise RuntimeError("CoreGraphics framework unavailable for live HID input")

    def _post_key(self, key: str, is_down: bool) -> None:
        norm = key.upper()
        if norm not in KEYCODES:
            raise ValueError(f"Unsupported key: {key!r}")
        if self.dry_run:
            self.events_log.append(HidEventRecord("key", norm, "down" if is_down else "up"))
            return
        ev = self._cg.CGEventCreateKeyboardEvent(None, KEYCODES[norm], bool(is_down))
        if not ev:
            raise RuntimeError(f"CGEventCreateKeyboardEvent failed for {norm}")
        try:
            self._cg.CGEventPost(_kCGHIDEventTap, ev)
        finally:
            self._cf.CFRelease(ev)
        self.events_log.append(HidEventRecord("key", norm, "down" if is_down else "up"))

    def _post_left_mouse(self, is_down: bool) -> None:
        if self.dry_run:
            self.events_log.append(
                HidEventRecord("mouse", "VK_LBUTTON", "down" if is_down else "up")
            )
            return
        ev_type = _kCGEventLeftMouseDown if is_down else _kCGEventLeftMouseUp
        ev = self._cg.CGEventCreateMouseEvent(
            None, ev_type, _CGPoint(1028.0, 664.0), _kCGMouseButtonLeft
        )
        if not ev:
            raise RuntimeError("CGEventCreateMouseEvent failed")
        try:
            self._cg.CGEventPost(_kCGHIDEventTap, ev)
        finally:
            self._cf.CFRelease(ev)
        self.events_log.append(
            HidEventRecord("mouse", "VK_LBUTTON", "down" if is_down else "up")
        )

    def hold_key(self, key: str) -> None:
        norm = key.upper()
        self._post_key(norm, True)
        self._held_keys.add(norm)

    def release_key(self, key: str) -> None:
        norm = key.upper()
        self._held_keys.discard(norm)
        self._post_key(norm, False)

    def press_key(self, key: str, hold_s: float = 0.08) -> None:
        norm = key.upper()
        self.hold_key(norm)
        try:
            if not self.dry_run and hold_s > 0.0:
                time.sleep(hold_s)
        finally:
            self.release_key(norm)

    def click_left(self, hold_s: float = 0.12) -> None:
        self._post_left_mouse(True)
        self._left_mouse_held = True
        try:
            if not self.dry_run and hold_s > 0.0:
                time.sleep(hold_s)
        finally:
            self._left_mouse_held = False
            self._post_left_mouse(False)

    def release_all(self) -> None:
        first_exc: BaseException | None = None
        for key in list(self._held_keys):
            try:
                self._post_key(key, False)
            except BaseException as exc:
                if first_exc is None:
                    first_exc = exc
            finally:
                self._held_keys.discard(key)
        if self._left_mouse_held:
            try:
                self._post_left_mouse(False)
            except BaseException as exc:
                if first_exc is None:
                    first_exc = exc
            finally:
                self._left_mouse_held = False
        if first_exc is not None:
            raise first_exc

    def __enter__(self) -> "HidDriver":
        return self

    def __exit__(self, exc_type: Any, exc: Any, tb: Any) -> None:
        self.release_all()

    def run_workload(self, steps: Sequence[tuple[str, str, float]]) -> None:
        """Execute a sequence of (action, arg, duration_s) steps with guaranteed cleanup.

        Supported actions:
        - ("press", key, hold_s)
        - ("hold", key, duration_s)
        - ("release", key, 0.0)
        - ("fire", "VK_LBUTTON", hold_s)
        - ("sleep", "", duration_s)
        """
        try:
            for action, arg, duration in steps:
                if action == "press":
                    self.press_key(arg, hold_s=duration)
                elif action == "hold":
                    self.hold_key(arg)
                    if not self.dry_run and duration > 0.0:
                        time.sleep(duration)
                elif action == "release":
                    self.release_key(arg)
                elif action == "fire":
                    self.click_left(hold_s=duration)
                elif action == "sleep":
                    self.events_log.append(HidEventRecord("sleep", "", "wait", duration))
                    if not self.dry_run and duration > 0.0:
                        time.sleep(duration)
                else:
                    raise ValueError(f"Unknown HID workload action: {action!r}")
        finally:
            self.release_all()


WORKLOAD_SCRIPTS: dict[str, list[tuple[str, str, float]]] = {
    "boot_smoke": [
        ("sleep", "", 1.5),
        ("press", "W", 0.12),
    ],
    "native_calm_sea": [
        ("press", "W", 0.12),
        ("sleep", "", 0.4),
        ("press", "W", 0.12),
        ("hold", "D", 1.2),
        ("release", "D", 0.0),
        ("hold", "A", 1.2),
        ("release", "A", 0.0),
        ("press", "TAB", 0.10),
        ("sleep", "", 1.5),
        ("press", "TAB", 0.10),
    ],
    "native_salvo_combat": [
        ("press", "W", 0.12),
        ("hold", "D", 0.8),
        ("release", "D", 0.0),
        ("fire", "VK_LBUTTON", 0.15),
        ("sleep", "", 0.8),
        ("fire", "VK_LBUTTON", 0.15),
        ("hold", "A", 1.0),
        ("release", "A", 0.0),
        ("fire", "VK_LBUTTON", 0.15),
    ],
    "native_island_grazing": [
        ("press", "W", 0.12),
        ("press", "W", 0.12),
        ("hold", "A", 2.0),
        ("release", "A", 0.0),
        ("sleep", "", 2.0),
        ("hold", "D", 1.5),
        ("release", "D", 0.0),
    ],
    "weather_camera_tour": [
        ("press", "W", 0.12),
        ("press", "TAB", 0.10),
        ("sleep", "", 1.5),
        ("hold", "D", 1.0),
        ("release", "D", 0.0),
        ("press", "TAB", 0.10),
        ("sleep", "", 1.5),
    ],
}
