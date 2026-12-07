"""PlatformIO pre-script: builds the web UI blob before the firmware.

PlatformIO compiles the CMake component sources itself and never runs CMake
custom commands, so the generated file is produced here; cmake/e4m.cmake
(e4m_embed_web) declares the same output for `idf.py`.
"""
import os
import subprocess
import sys

Import("env")  # noqa: F821  (SCons)

root = env.subst("$PROJECT_DIR")  # noqa: F821
out = os.path.join(root, "build", "web")
lang = env.GetProjectOption("custom_ui_lang", "en")  # noqa: F821
cmd = [
    sys.executable, os.path.join(root, "tools", "build_web.py"),
    "--lang", lang, "--out", out,
    "--pack", os.path.join(out, "web.bin"),
    "--pack-cpp", os.path.join(out, "web_blob.cpp"),
]
print("Building the web UI (language %s)" % lang)
if subprocess.call(cmd, cwd=root) != 0:
    env.Exit(1)  # noqa: F821
