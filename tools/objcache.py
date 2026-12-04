"""Compiles that are skipped when nothing they read has changed: the object cache build_app.py and firmware/build.py
share. Standard library only.

Each object has a key file beside it (<object>.key, JSON): the whole command, the compiler's identity (its resolved
path, size and modification time, so another version is another key) and a SHA-256 of every file the compile read
(the source and each header, from the compiler's own dependency list: GCC's -MD, cl6x's --preproc_dependency). The
compile runs again when any of them differs or the object is missing; a skipped compile leaves the object as the
last one wrote it, so a build from the cache is byte for byte the build that made it.
"""
import fcntl
import hashlib
import json
import os
import shlex
import subprocess
from pathlib import Path

compiled = []                                  # the sources compiled (not skipped) by this process, for tests


def identity(compiler):
    path = Path(compiler).resolve()
    stat = path.stat()
    return f"{path} {stat.st_size} {stat.st_mtime_ns}"


def _digest(path):
    try:
        return hashlib.sha256(Path(path).read_bytes()).hexdigest()
    except OSError:
        return None


def _dependencies(depfile, cwd):
    """The files a Make-style dependency list names after its first colon, relative paths from cwd."""
    text = Path(depfile).read_text().replace("\\\n", " ")
    files = []
    for line in text.splitlines():
        if ":" not in line:
            continue
        target, _, rest = line.partition(": ")
        if not rest and line.rstrip().endswith(":"):
            continue                           # a phony target GCC's -MP adds; not used, but harmless
        for word in shlex.split(rest.replace("\\ ", "\0")):
            word = word.replace("\0", " ")
            path = Path(word)
            files.append(str(path if path.is_absolute() else (Path(cwd) / path).resolve()))
    return sorted(set(files))


def compile(command, compiler, obj, cwd, kind):
    """Runs command (a list; it must write obj) unless obj's key says nothing changed. kind "gcc" or "cl6x": how to
    ask the compiler for its dependency list. Returns obj. Processes building the same folder at once (the test
    suite's) take turns on each object: a lock file beside it, held while it is checked and compiled."""
    obj = Path(obj)
    with open(obj.with_name(obj.name + ".lock"), "w") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        return _compile(command, compiler, obj, Path(cwd), kind)


def _compile(command, compiler, obj, cwd, kind):
    keyfile, depfile = obj.with_name(obj.name + ".key"), obj.with_name(obj.name + ".d")
    command = [str(part) for part in command]
    me = identity(compiler)
    try:
        key = json.loads(keyfile.read_text())
        if (obj.exists() and key["command"] == command and key["compiler"] == me
                and all(_digest(path) == digest for path, digest in key["deps"].items())):
            return obj
    except (OSError, ValueError, KeyError):
        pass
    keyfile.unlink(missing_ok=True)
    extra = ["-MD", "-MF", str(depfile)] if kind == "gcc" else [f"--preproc_dependency={depfile}",
                                                                "--preproc_with_compile"]
    subprocess.run(command[:1] + extra + command[1:], cwd=cwd, check=True)
    deps = {path: _digest(path) for path in _dependencies(depfile, cwd)}
    partial = keyfile.with_name(keyfile.name + f".{os.getpid()}")
    partial.write_text(json.dumps({"command": command, "compiler": me, "deps": deps}, indent=1) + "\n")
    os.replace(partial, keyfile)
    compiled.append(command[-1])
    return obj
