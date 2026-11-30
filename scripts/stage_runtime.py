"""Stage a portable GStreamer runtime for one Windows architecture."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess

PLUGINS = """app coreelements nice webrtc dtls srtp rtpmanager rtp vpx opus
audiomixer audiotestsrc videotestsrc videoconvertscale videorate
d3d11 audioconvert audioresample volume playback typefindfunctions
audiofx videofilter""".split()


def stage(build, sdk, output, objdump, defer_capture):
    # Preserve the SDK's relative bin/lib/libexec layout for plugin discovery.
    libs = {p.name.lower(): p for p in (sdk / "bin").glob("*.dll")}
    if not libs:
        raise ValueError("Expected a Windows GStreamer SDK with bin/*.dll")
    todo = []
    capture = build / "ScreenshoterCapture.dll"
    if capture.is_file():
        todo.append((capture, Path("bin") / capture.name))
    elif not defer_capture:
        raise FileNotFoundError(f"Build {capture} with scripts/build_capture.ps1 first")
    for role in ("Client", "Supervisor"):
        name = f"Screenshoter{role}.exe"
        todo.append((build / name, Path("bin") / name))
    audio_plugin = "wasapi2" if list((sdk / "lib/gstreamer-1.0").glob("*gstwasapi2.dll")) else "wasapi"
    for plugin in [*PLUGINS, audio_plugin]:
        candidates = [p for p in (sdk / "lib/gstreamer-1.0").glob(f"*gst{plugin}.dll")]
        if len(candidates) != 1:
            raise ValueError(f"Missing or ambiguous GStreamer plugin: {plugin}")
        todo.append((candidates[0], candidates[0].relative_to(sdk)))
    scanner = sdk / "libexec/gstreamer-1.0/gst-plugin-scanner.exe"
    todo.append((scanner, scanner.relative_to(sdk)))
    copied = set()
    while todo:
        source, relative = todo.pop()
        if relative in copied:
            continue
        copied.add(relative)
        dest = output / relative
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(source, dest)
        listing = subprocess.check_output([objdump, "-p", str(source)], text=True, errors="replace")
        for name in re.findall(r"DLL Name:\s+(\S+)", listing, flags=re.I):
            dep = libs.get(name.lower())
            if dep is not None:
                todo.append((dep, Path("bin") / dep.name))
    shutil.copytree(build / "identity", output / "identity", dirs_exist_ok=True)
    licenses = sdk / "share/licenses"
    if licenses.is_dir():
        shutil.copytree(licenses, output / "share/licenses", dirs_exist_ok=True)
    print(f"Staged {len(copied)} executables, libraries and plugins in {output}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("build", "sdk", "output"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--objdump", default="objdump")
    parser.add_argument("--defer-capture", action="store_true", help="stage the WinRT DLL later on a Windows builder")
    args = parser.parse_args()
    stage(args.build, args.sdk, args.output, args.objdump, args.defer_capture)
