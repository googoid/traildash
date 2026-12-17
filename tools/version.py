# PlatformIO pre-build script: the git revision as FW_VERSION, for src/version.cpp only
# (a define for every file would rebuild the whole firmware after each commit).
import subprocess

Import("env")


def revision():
    try:
        return subprocess.check_output(
            ["git", "describe", "--always", "--dirty", "--abbrev=7"],
            cwd=env.subst("$PROJECT_DIR"), stderr=subprocess.DEVNULL, text=True).strip()
    except Exception:
        return "unknown"


def with_version(env, node):
    return env.Object(node, CPPDEFINES=list(env.get("CPPDEFINES", [])) + [("FW_VERSION", env.StringifyMacro(revision()))])


env.AddBuildMiddleware(with_version, "*/src/version.cpp")
