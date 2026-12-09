#!/usr/bin/env python3
"""Headless UI & HUD interface test harness for FreeFT.

Runs FreeFT inside headless gamescope (1280x800), drives main-menu dialogs and
in-game HUD layers via xdotool, captures screenshots with gamescopectl, and
verifies that the process stays alive and every screenshot is a valid non-empty PNG.
"""

import argparse
import os
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Optional, Tuple

WINDOW_W = 1280
WINDOW_H = 800
PNG_MAGIC = b"\x89PNG\r\n\x1a\n"


@dataclass
class CheckResult:
	name: str
	passed: bool
	detail: str = ""


def read_png_size(path: Path) -> Optional[Tuple[int, int]]:
	try:
		with open(path, "rb") as f:
			header = f.read(24)
		if len(header) >= 24 and header[:8] == PNG_MAGIC:
			w, h = struct.unpack(">II", header[16:24])
			return (w, h)
	except OSError:
		pass
	return None


def verify_png(path: Path) -> Tuple[bool, str]:
	if not path.exists():
		return False, f"missing file: {path}"
	size = path.stat().st_size
	if size == 0:
		return False, f"empty file: {path}"
	dims = read_png_size(path)
	if dims is None:
		return False, f"invalid PNG header ({size} bytes): {path}"
	return True, f"{dims[0]}x{dims[1]} ({size} bytes)"


def detect_menu_origin(freeft_path: Path) -> Tuple[int, int]:
	"""Compute MainMenuLoop::m_back_rect.min() at 1280x800."""
	back_w, back_h = 800, 600
	base_dir = freeft_path.resolve().parent
	for rel in (
		"data/gui/back/flaminghelmet.png",
		"data/textures/gui/back/flaminghelmet.png",
	):
		dims = read_png_size(base_dir / rel)
		if dims is not None:
			back_w, back_h = dims
			break
	return (WINDOW_W // 2 - back_w // 2, WINDOW_H // 2 - back_h // 2)


class GamescopeSession:
	"""Manages a headless gamescope session running FreeFT."""

	def __init__(self, freeft_cmd: List[str], work_dir: Path, runtime_dir: Path):
		self.freeft_cmd = freeft_cmd
		self.work_dir = work_dir
		self.runtime_dir = runtime_dir
		self.proc: Optional[subprocess.Popen] = None
		self.env_file: Optional[Path] = None
		self.child_env: Dict[str, str] = {}

	def start(self, startup_timeout: float = 20.0) -> Tuple[bool, str]:
		fd, env_path = tempfile.mkstemp(prefix="freeft_gs_env_", suffix=".txt")
		os.close(fd)
		self.env_file = Path(env_path)

		base_env = os.environ.copy()
		base_env["XDG_RUNTIME_DIR"] = str(self.runtime_dir)

		# Record DISPLAY / GAMESCOPE_WAYLAND_DISPLAY assigned by gamescope before exec'ing FreeFT.
		wrapper = (
			'printf "DISPLAY=%s\\nGAMESCOPE_WAYLAND_DISPLAY=%s\\nWAYLAND_DISPLAY=%s\\n" '
			'"$DISPLAY" "$GAMESCOPE_WAYLAND_DISPLAY" "$WAYLAND_DISPLAY" > "$1"; '
			'shift; exec "$@"'
		)
		cmd = [
			"gamescope",
			"--backend",
			"headless",
			"-W",
			str(WINDOW_W),
			"-H",
			str(WINDOW_H),
			"--",
			"sh",
			"-c",
			wrapper,
			"_",
			str(self.env_file),
			*self.freeft_cmd,
		]

		self.proc = subprocess.Popen(
			cmd,
			cwd=str(self.work_dir),
			env=base_env,
			stdout=subprocess.PIPE,
			stderr=subprocess.STDOUT,
			start_new_session=True,
		)

		deadline = time.monotonic() + startup_timeout
		while time.monotonic() < deadline:
			if self.proc.poll() is not None:
				out = ""
				if self.proc.stdout:
					out = self.proc.stdout.read().decode("utf-8", errors="replace")[-400:]
				return False, f"gamescope/freeft exited early (rc={self.proc.returncode}): {out.strip()}"
			if self.env_file.exists() and self.env_file.stat().st_size > 0:
				parsed: Dict[str, str] = {}
				for line in self.env_file.read_text(encoding="utf-8", errors="replace").splitlines():
					if "=" in line:
						k, v = line.split("=", 1)
						if v:
							parsed[k.strip()] = v.strip()
				if "DISPLAY" in parsed:
					self.child_env = base_env.copy()
					self.child_env.update(parsed)
					break
			time.sleep(0.1)

		if "DISPLAY" not in self.child_env:
			return False, "timed out waiting for gamescope DISPLAY"

		# Wait for an X11 window to appear on the nested display.
		win_deadline = time.monotonic() + startup_timeout
		window_ready = False
		while time.monotonic() < win_deadline:
			if self.proc.poll() is not None:
				return False, f"freeft exited before window appeared (rc={self.proc.returncode})"
			r = subprocess.run(
				["xdotool", "search", "--onlyvisible", "--name", "."],
				env=self.child_env,
				stdout=subprocess.PIPE,
				stderr=subprocess.DEVNULL,
				timeout=5,
			)
			if r.returncode == 0 and r.stdout.strip():
				window_ready = True
				break
			time.sleep(0.2)

		if not window_ready:
			return False, "timed out waiting for FreeFT window"

		return True, f"DISPLAY={self.child_env.get('DISPLAY')}"

	def is_alive(self) -> bool:
		return self.proc is not None and self.proc.poll() is None

	def click(self, x: int, y: int, settle: float = 0.6) -> None:
		subprocess.run(
			["xdotool", "mousemove", "--sync", str(x), str(y)],
			env=self.child_env,
			check=True,
			timeout=10,
		)
		time.sleep(0.1)
		subprocess.run(
			["xdotool", "click", "1"],
			env=self.child_env,
			check=True,
			timeout=10,
		)
		if settle > 0:
			time.sleep(settle)

	def key(self, keysym: str, settle: float = 0.6) -> None:
		subprocess.run(
			["xdotool", "key", "--clearmodifiers", keysym],
			env=self.child_env,
			check=True,
			timeout=10,
		)
		if settle > 0:
			time.sleep(settle)

	def screenshot(self, out_path: Path, timeout: float = 10.0) -> Tuple[bool, str]:
		if out_path.exists():
			out_path.unlink()
		r = subprocess.run(
			["gamescopectl", "screenshot", str(out_path)],
			env=self.child_env,
			stdout=subprocess.PIPE,
			stderr=subprocess.PIPE,
			timeout=timeout,
		)
		if r.returncode != 0:
			err = (r.stderr or r.stdout).decode("utf-8", errors="replace").strip()
			return False, f"gamescopectl failed (rc={r.returncode}): {err}"

		deadline = time.monotonic() + timeout
		while time.monotonic() < deadline:
			ok, detail = verify_png(out_path)
			if ok:
				return True, detail
			time.sleep(0.1)

		return verify_png(out_path)

	def stop(self) -> None:
		if self.proc is not None:
			if self.proc.poll() is None:
				try:
					os.killpg(os.getpgid(self.proc.pid), signal.SIGTERM)
				except ProcessLookupError:
					pass
				try:
					self.proc.wait(timeout=5)
				except subprocess.TimeoutExpired:
					try:
						os.killpg(os.getpgid(self.proc.pid), signal.SIGKILL)
					except ProcessLookupError:
						pass
					self.proc.wait(timeout=3)
			self.proc = None
		if self.env_file is not None:
			try:
				self.env_file.unlink(missing_ok=True)
			except OSError:
				pass
			self.env_file = None


def run_phase1_main_menu(
	freeft_path: Path, out_dir: Path, runtime_dir: Path
) -> List[CheckResult]:
	results: List[CheckResult] = []
	origin_x, origin_y = detect_menu_origin(freeft_path)

	# MainMenuLoop button offsets relative to m_back_rect.min() (+110, +18 to hit center).
	btn_single = (origin_x + 610, origin_y + 88)
	btn_multi = (origin_x + 610, origin_y + 133)
	btn_options = (origin_x + 610, origin_y + 223)
	btn_credits = (origin_x + 610, origin_y + 268)

	cmd = [str(freeft_path), "-nosound", "-res", str(WINDOW_W), str(WINDOW_H)]
	session = GamescopeSession(cmd, freeft_path.parent, runtime_dir)

	try:
		ok, detail = session.start(startup_timeout=20.0)
		results.append(CheckResult("Phase 1: launch main menu", ok, detail))
		if not ok:
			return results

		# Allow initial transition / rendering to settle.
		time.sleep(1.2)

		def capture_step(label: str, filename: str) -> None:
			if not session.is_alive():
				results.append(CheckResult(label, False, "freeft process died"))
				return
			ok_cap, det_cap = session.screenshot(out_dir / filename)
			alive = session.is_alive()
			results.append(
				CheckResult(
					label,
					ok_cap and alive,
					det_cap if alive else "freeft process died after screenshot",
				)
			)

		# 01: Main menu
		capture_step("Phase 1: 01_main_menu.png", "01_main_menu.png")

		# 02: Options dialog -> dismiss
		session.click(*btn_options, settle=0.6)
		capture_step("Phase 1: 02_options.png", "02_options.png")
		session.key("Escape", settle=0.5)

		# 03: Credits dialog -> dismiss
		session.click(*btn_credits, settle=0.6)
		capture_step("Phase 1: 03_credits.png", "03_credits.png")
		session.key("Escape", settle=0.5)

		# 04: Multiplayer menu -> dismiss (HudLayer slide animation needs ~0.8s)
		session.click(*btn_multi, settle=0.9)
		capture_step("Phase 1: 04_multiplayer.png", "04_multiplayer.png")
		session.key("Escape", settle=0.9)

		# 05: Single Player file dialog
		session.click(*btn_single, settle=0.6)
		capture_step("Phase 1: 05_singleplayer_dialog.png", "05_singleplayer_dialog.png")
		session.key("Escape", settle=0.4)

		alive_end = session.is_alive()
		results.append(
			CheckResult(
				"Phase 1: process alive throughout",
				alive_end,
				"alive" if alive_end else "process exited unexpectedly",
			)
		)
	except Exception as exc:
		results.append(CheckResult("Phase 1: exception", False, str(exc)))
	finally:
		session.stop()

	return results


def run_phase2_ingame(
	freeft_path: Path, out_dir: Path, runtime_dir: Path
) -> List[CheckResult]:
	results: List[CheckResult] = []
	cmd = [
		str(freeft_path),
		"-nosound",
		"-res",
		str(WINDOW_W),
		str(WINDOW_H),
		"mission02.mod",
	]
	session = GamescopeSession(cmd, freeft_path.parent, runtime_dir)

	try:
		ok, detail = session.start(startup_timeout=30.0)
		results.append(CheckResult("Phase 2: launch mission02.mod", ok, detail))
		if not ok:
			return results

		# Wait for map load, dismiss the mission briefing modal, and let first frames render.
		time.sleep(2.5)
		session.key("Return", settle=0.7)

		def capture_step(label: str, filename: str) -> None:
			if not session.is_alive():
				results.append(CheckResult(label, False, "freeft process died"))
				return
			ok_cap, det_cap = session.screenshot(out_dir / filename)
			alive = session.is_alive()
			results.append(
				CheckResult(
					label,
					ok_cap and alive,
					det_cap if alive else "freeft process died after screenshot",
				)
			)

		# 06: In-game viewport + main HUD
		capture_step("Phase 2: 06_ingame.png", "06_ingame.png")

		# 07: Inventory HUD layer ('i')
		session.key("i", settle=0.7)
		capture_step("Phase 2: 07_hud_inventory.png", "07_hud_inventory.png")

		# 08: Character HUD layer ('c')
		session.key("c", settle=0.7)
		capture_step("Phase 2: 08_hud_character.png", "08_hud_character.png")

		# 09: Class HUD layer ('v')
		session.key("v", settle=0.7)
		capture_step("Phase 2: 09_hud_class.png", "09_hud_class.png")

		# 10: Options HUD layer ('o')
		session.key("o", settle=0.7)
		capture_step("Phase 2: 10_hud_options.png", "10_hud_options.png")

		# 11: Console ('`' -> grave)
		session.key("grave", settle=0.7)
		capture_step("Phase 2: 11_console.png", "11_console.png")

		alive_end = session.is_alive()
		results.append(
			CheckResult(
				"Phase 2: process alive throughout",
				alive_end,
				"alive" if alive_end else "process exited unexpectedly",
			)
		)
	except Exception as exc:
		results.append(CheckResult("Phase 2: exception", False, str(exc)))
	finally:
		session.stop()

	return results


def ensure_runtime_dir() -> Tuple[Path, bool]:
	existing = os.environ.get("XDG_RUNTIME_DIR")
	if existing and os.path.isdir(existing) and os.access(existing, os.W_OK):
		return Path(existing), False
	tmp = Path(tempfile.mkdtemp(prefix="freeft_xdg_runtime_"))
	os.chmod(tmp, 0o700)
	return tmp, True


def main() -> int:
	parser = argparse.ArgumentParser(
		description="Headless FreeFT main menu & in-game HUD interface QA test."
	)
	parser.add_argument(
		"--freeft",
		default="./freeft",
		help="Path to the FreeFT executable (default: ./freeft)",
	)
	parser.add_argument(
		"--out-dir",
		default="/tmp/freeft_ui_test",
		help="Directory for captured screenshots (default: /tmp/freeft_ui_test)",
	)
	parser.add_argument(
		"--skip-ingame",
		action="store_true",
		help="Skip Phase 2 (in-game HUD tests)",
	)
	args = parser.parse_args()

	for tool in ("gamescope", "gamescopectl", "xdotool"):
		if shutil.which(tool) is None:
			print(f"ERROR: required tool '{tool}' not found in PATH", file=sys.stderr)
			return 1

	freeft_path = Path(args.freeft).resolve()
	if not freeft_path.is_file() or not os.access(freeft_path, os.X_OK):
		print(f"ERROR: FreeFT executable not found or not executable: {freeft_path}", file=sys.stderr)
		return 1

	out_dir = Path(args.out_dir).resolve()
	out_dir.mkdir(parents=True, exist_ok=True)

	runtime_dir, created_runtime_dir = ensure_runtime_dir()
	all_results: List[CheckResult] = []

	try:
		print(f"FreeFT UI test: binary={freeft_path}, out_dir={out_dir}")
		all_results.extend(run_phase1_main_menu(freeft_path, out_dir, runtime_dir))
		if not args.skip_ingame:
			all_results.extend(run_phase2_ingame(freeft_path, out_dir, runtime_dir))
	finally:
		if created_runtime_dir:
			shutil.rmtree(runtime_dir, ignore_errors=True)

	passed = sum(1 for r in all_results if r.passed)
	failed = len(all_results) - passed

	print("\nFreeFT Interface Test Summary:")
	print(f"  {'Check':<42} {'Status':<6} Details")
	print(f"  {'-' * 42} {'-' * 6} {'-' * 30}")
	for r in all_results:
		status = "PASS" if r.passed else "FAIL"
		print(f"  {r.name:<42} {status:<6} {r.detail}")
	print(f"\nTotals: {len(all_results)} checks, {passed} passed, {failed} failed.")
	print(f"Screenshots saved in: {out_dir}")

	return 0 if failed == 0 else 1


if __name__ == "__main__":
	sys.exit(main())
