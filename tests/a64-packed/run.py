"""Compare native a64-macos FTLC binaries. No downloads or build cache."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import statistics
import subprocess
import tempfile
import time

HERE = Path(__file__).resolve().parent


def run(cmd, **kwargs):
    return subprocess.check_output(cmd, text=True, **kwargs)


def function(text, name):
    return text.split("func " + name + "(", 1)[1].split("\n}", 1)[0]


def verify(compiler, flags, candidate, directory):
    verify_env = dict(os.environ, FTLC_NOCACHE="1", FTLC_VERIFY_IR="1")
    cmd = [compiler, *flags, "probe.c"]
    ir = run(cmd + ["-S", "--emit-ir"], env=verify_env, cwd=directory)
    for name in ("packed32", "packed64", "old_value"):
        assert ("Load.i8 " if candidate else "Load.i32") in function(ir, name)
    for name in ("device", "atomic_word"):
        assert "Syscall " in function(ir, name)
    for name in ("shared", "mismatch", "shared_shift", "wrong_scale"):
        assert "Load.i32" in function(ir, name)
    old = function(ir, "old_value")
    assert old.index("Load.") < old.index("Store.")
    run(cmd + ["-o", "check"], env=verify_env, cwd=directory)
    run([directory / "check"])


def measure(compilers, directory, rounds):
    report = {
        "machine": run(["sysctl", "-n", "machdep.cpu.brand_string"]).strip(),
        "macos": platform.mac_ver()[0],
        "rounds": rounds,
        "compilers": {
            label: hashlib.sha256(path.read_bytes()).hexdigest()
            for label, path in compilers.items()
        },
        "sources": {},
        "levels": {},
    }
    for path in directory.glob("*"):
        report["sources"][path.name] = hashlib.sha256(path.read_bytes()).hexdigest()
    outputs = {}
    env = dict(os.environ, FTLC_NOCACHE="1")
    for level in ("-O2", "-O3"):
        samples = report["levels"][level] = {}
        commands = {}
        for label, compiler in compilers.items():
            verify(compiler, [level], label == "candidate", directory)
            cmd = [compiler, level, "bench.c"]
            ir = run(
                cmd + ["-S", "--emit-ir"],
                env=dict(env, FTLC_VERIFY_IR="1"),
                cwd=directory,
            )
            binary = directory / label
            commands[label] = cmd + ["-o", binary]
            run(commands[label], env=env, cwd=directory)
            text = run(["size", "-m", binary])
            samples[label] = {
                "text_bytes": int(re.search(r"Section __text: (\d+)", text)[1]),
                "gather_byte_loads": function(ir, "gather").count("Load.i8 "),
                "ns": {"compile": []},
            }
        for i in range(-2, rounds):
            for label in list(compilers)[:: 1 if i % 2 == 0 else -1]:
                start = time.perf_counter_ns()
                run(commands[label], env=env, cwd=directory)
                elapsed = time.perf_counter_ns() - start
                timings = samples[label]["ns"]
                if i >= 0:
                    timings["compile"].append(elapsed)
                for line in run([directory / label]).splitlines():
                    key, ns, checksum = line.split()
                    assert outputs.setdefault(key, checksum) == checksum, (
                        label,
                        level,
                        key,
                    )
                    if i >= 0:
                        timings.setdefault(key, []).append(int(ns))
        for label, row in samples.items():
            assert all(len(seq) == rounds for seq in row["ns"].values())
            required = {"compile", "gather", "chain", "reference"}
            assert set(row["ns"]) == required
            row["median_ms"] = {
                k: statistics.median(v) / 1e6 for k, v in row["ns"].items()
            }
            print(level, label, row["text_bytes"], row["median_ms"], flush=True)
    report["checksums"] = outputs
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("original", type=Path)
    parser.add_argument("candidate", type=Path)
    parser.add_argument("result", type=Path)
    parser.add_argument("--rounds", type=int, default=30)
    args = parser.parse_args()
    if not __debug__:
        parser.error("run with Python assertions enabled")
    if platform.system() != "Darwin" or platform.machine() != "arm64":
        parser.error("this benchmark requires native Apple silicon")
    if args.rounds < 2 or args.rounds % 2:
        parser.error("use an even number of rounds")
    with tempfile.TemporaryDirectory() as temp:
        directory = Path(temp).resolve()
        for name in ("bench.c", "probe.c"):
            shutil.copyfile(HERE / name, directory / name)
        result = measure(
            dict(original=args.original.resolve(), candidate=args.candidate.resolve()),
            directory,
            args.rounds,
        )
        args.result.write_text(json.dumps(result, indent=2) + "\n")
