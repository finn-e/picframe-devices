import os

Import("env")

ver = os.environ.get("FW_VERSION", "0.1.0").strip().lstrip("v") or "0.1.0"
env.Append(CPPDEFINES=[("FW_VERSION", env.StringifyMacro(ver))])
