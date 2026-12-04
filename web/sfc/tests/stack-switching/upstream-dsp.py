"""Write a Clang VFS overlay using the exact DSP and SMP blobs from upstream ares."""

import json
from pathlib import Path
import subprocess
import sys

root = Path(__file__).resolve().parents[4]
output = Path(sys.argv[1]).resolve()
base = "1875ec6ec4942e162b1ac84ed482dc8d960ed69f"
files = ("ares/sfc/dsp/dsp.cpp", "ares/sfc/dsp/dsp.hpp", "ares/sfc/smp/timing.cpp")
roots = []
for name in files:
    blob = f"{base}:{name}"
    copy = output / name
    copy.parent.mkdir(parents=True, exist_ok=True)
    copy.write_bytes(subprocess.check_output(["git", "show", blob], cwd=root))
    actual = subprocess.check_output(["git", "hash-object", copy], cwd=root)
    expected = subprocess.check_output(["git", "rev-parse", blob], cwd=root)
    if actual != expected:
        raise ValueError(f"{name} differs from {blob}")
    roots.append({"type": "file", "name": str(root / name), "external-contents": str(copy)})

# Keep the original paths for relative includes and apply the overlay only during C++ compilation.
(output / "overlay.json").write_text(json.dumps({"version": 0, "use-external-names": False, "roots": roots}))
(output / "overlay.cmake").write_text(
    'add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:SHELL:-ivfsoverlay \'${CMAKE_CURRENT_LIST_DIR}/overlay.json\'>")\n'
)
