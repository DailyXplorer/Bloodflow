import os
import re
import subprocess
import sys
from pathlib import Path

RUNTIME = re.compile(r"^(vcruntime|msvcp|concrt|ucrtbased|libgcc|libstdc|clang_rt)", re.I)
API_SET = re.compile(r"^(api|ext)-ms-", re.I)


def libs_of(program):
    told = subprocess.run(["dumpbin", "/nologo", "/dependents", str(program)], capture_output=True, text=True, check=True)
    return re.findall(r"^    (\S+\.dll)\s*$", told.stdout, re.I | re.M)


def is_found(lib, folder):
    if (folder / lib).exists() or API_SET.match(lib):
        return True
    system = Path(os.environ["SystemRoot"], "System32", lib)
    return not RUNTIME.match(lib) and system.exists()


def missing_from(folder, programs):
    for program in programs:
        for lib in libs_of(program):
            if not is_found(lib, folder):
                yield f"{program.name} needs {lib}"


def main():
    folder = Path(sys.argv[1])
    programs = sorted([*folder.glob("*.exe"), *folder.glob("*.dll")])
    missing = list(missing_from(folder, programs))
    print("\n".join(missing) or f"checked the libraries of {len(programs)} programs")
    return 1 if missing or not programs else 0


if __name__ == "__main__":
    sys.exit(main())
