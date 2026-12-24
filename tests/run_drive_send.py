"""Run in the x64 MSVC shell after building the runtime. No server required.

Verifies:
- DriveSend.c: virtual-channel file response coalescing produces byte-identical
  wire output while collapsing many transport writes, and never replays failures.
- InputBatch.c: freerdp_input_send_batched packs exact Fast-Path / Slow-Path wire
  events, respects 15-events-per-PDU grouping and input suspension guards.
"""
import os
import subprocess
from pathlib import Path


def main():
    root = Path(__file__).resolve().parents[1]
    runtime = root / "build/runtime"
    # The transport callbacks are internal. Link the actual runtime objects
    # into local test executables without exposing new DLL entry points.
    lines = (runtime / "build.ninja").read_text(encoding="utf8").splitlines()
    rule = next(i for i, line in enumerate(lines)
                if line.startswith(r"build libfreerdp\freerdp3.dll "))
    objects = lines[rule].split(": ", 1)[1].split(" ", 1)[1].split(" |", 1)[0]
    libs = next(line.split(" = ", 1)[1] for line in lines[rule + 1:rule + 12]
                if line.startswith("  LINK_LIBRARIES = "))
    (runtime / "send-link.rsp").write_text(objects + " " + libs, encoding="utf8")
    commands = subprocess.check_output(
        ["ninja", "-t", "commands", "libfreerdp/CMakeFiles/freerdp.dir/core/channels.c.obj"],
        cwd=runtime, text=True)
    flags, marker, _ = commands.splitlines()[-1].partition("/showIncludes")
    if not marker or "/nologo" not in flags:
        raise RuntimeError("Expected the MSVC Ninja configuration from build_video.py")

    env = os.environ.copy()
    env["PATH"] = os.pathsep.join([str(runtime / "winpr/libwinpr"),
                                  str(root / ".deps/vcpkg-master/installed/x64-windows/bin"),
                                  env["PATH"]])
    for src_name, exe_name in [("DriveSend.c", "DriveSend.exe"),
                               ("InputBatch.c", "InputBatch.exe")]:
        obj_name = Path(exe_name).with_suffix(".obj").name
        subprocess.run(flags + f" /Isource /c ../../tests/{src_name} /Fo{obj_name}",
                       cwd=runtime, check=True)
        subprocess.run(["link", "/nologo", "/LTCG", f"/out:{exe_name}", obj_name,
                        "@send-link.rsp"], cwd=runtime, check=True)
        subprocess.run([runtime / exe_name], cwd=runtime, env=env, check=True)


if __name__ == "__main__":
    main()
