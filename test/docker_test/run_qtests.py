#!/usr/bin/env python3
"""Run the JNI test files in one job, from the module root. Optional arguments prefix qore (e.g. gosu qore:qore)."""

import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time

GIB = 1024 ** 3


def job_count(root=Path("/sys/fs/cgroup"), proc=Path("/proc")):
    # As in module-xml's cpu-jobs.sh, a privileged runner may see the node's cgroup root.
    cpus = int(subprocess.check_output(["nproc"]))
    memory = next(int(line.split()[1]) * 1024 for line in (proc / "meminfo").read_text().splitlines()
                  if line.startswith("MemAvailable:"))
    group = root
    for line in (proc / "self/cgroup").read_text().splitlines():
        if line.startswith("0::") and ".." not in Path(line[3:]).parts:
            group = root / line[3:].lstrip("/")
    while True:
        if (group / "cpu.max").is_file():
            quota, period = (group / "cpu.max").read_text().split()
            if quota != "max":
                cpus = min(cpus, int(quota) // int(period))
        if (group / "memory.max").is_file():
            limit = (group / "memory.max").read_text().strip()
            if limit != "max":
                memory = min(memory, int(limit))
        if group == root:
            break
        group = group.parent
    # Reserve one GiB outside each embedded JVM's one GiB heap for native code and child processes.
    return max(1, min(4, int(os.getenv("QORE_TEST_JOBS") or "4"), cpus, memory // (2 * GIB)))


def serial(path):
    # Qore run_tests.sh permits one serial file alongside independent files.
    return any(line.startswith(b"# test-parallel: serial - ") for line in path.read_bytes().splitlines())


def stop_group(process, sig):
    try:
        os.killpg(process.pid, sig)
    except ProcessLookupError:
        pass


def run(files, command, jobs, timeout, env):
    """Keep each file's output together, as in module-xml's run-qtests.sh."""
    if not files:
        raise ValueError("empty test group")
    ordinary, shared = [], []
    for path in sorted(files, reverse=True):
        (shared if serial(path) else ordinary).append(path)
    active = {}
    failed = []
    print(f"running {len(files)} test files, {jobs} in parallel, {len(shared)} serial", flush=True)
    with tempfile.TemporaryDirectory() as logs:
        try:
            while ordinary or shared or active:
                while len(active) < jobs:
                    use_serial = bool(shared) and not any(item[2] for item in active.values())
                    if not use_serial and not ordinary:
                        break
                    path = (shared if use_serial else ordinary).pop()
                    log = Path(logs) / path.name
                    with log.open("wb") as out:
                        process = subprocess.Popen([*command, str(path), "-vv"], env=env, stdin=subprocess.DEVNULL,
                                                   stdout=out, stderr=subprocess.STDOUT, start_new_session=True)
                    active[process] = (path, time.monotonic(), use_serial, log)
                for process, (path, start, _, log) in list(active.items()):
                    elapsed = time.monotonic() - start
                    status = process.poll()
                    if status is None:
                        if elapsed < timeout:
                            continue
                        stop_group(process, signal.SIGKILL)
                        process.wait()
                        status = f"timeout after {timeout}s"
                    del active[process]
                    print(f"==== {path} ({elapsed:.1f}s)", flush=True)
                    with log.open("rb") as src:
                        shutil.copyfileobj(src, sys.stdout.buffer)
                    log.unlink()
                    print(f"\n==== {path}: {'FAILED ' + str(status) if status else 'OK'}", flush=True)
                    if status:
                        failed.append(str(path))
                if len(active) == jobs or (not ordinary and active):
                    time.sleep(0.05)
        finally:
            for process in active:
                stop_group(process, signal.SIGKILL)
                process.wait()
    return failed


def main(prefix):
    jobs = job_count()
    timeout = int(os.getenv("QTEST_FILE_TIMEOUT") or "600")
    if timeout <= 0:
        raise ValueError("QTEST_FILE_TIMEOUT must be positive")
    env = dict(os.environ, QORE_JNI_MAX_HEAP_SIZE="1g")
    command = [*prefix, "qore", "--enable-debug"]
    files = list(Path("test").glob("*.qtest"))
    if not env.get("do_jms_test"):
        files.remove(Path("test/jms.qtest"))
    failed = run(files, command + env.get("FLYWAY_TEST_ARGS", "").split(), jobs, timeout, env)

    # The Log4j fixture needs its own classpath. Keep the module-origin check around both groups.
    log_env = dict(env, QORE_JNI_CLASSPATH=env["LOG4Q_TEST_CLASSPATH"])
    failed += run(list(Path("test/log4q").glob("*.qtest")), command, 1, timeout, log_env)
    check = subprocess.call(["test/docker_test/check-loaded-modules.sh", str(Path.cwd() / "build"), *prefix])
    if not check:
        failed += run(list(Path("test/JakartaJms/unit").glob("*.qtest")), command, jobs, timeout, env)
        if env.get("JMS_CONNECTION") and Path(env["ARTEMIS_JAR_DIR"], "artemis-jakarta-client-all.jar").is_file():
            # The integration files share the same Artemis broker and queue names.
            env["ARTEMIS_CLASSPATH"] = str(Path(env["ARTEMIS_JAR_DIR"], "artemis-jakarta-client-all.jar"))
            failed += run(list(Path("test/JakartaJms/integration").glob("*.qtest")), command, 1, timeout, env)
    if failed:
        print("-- failed tests:", *failed)
    return int(bool(failed or check))


if __name__ == "__main__":
    def interrupted(sig, frame):
        raise SystemExit(128 + sig)

    for sig in (signal.SIGTERM, signal.SIGHUP):
        signal.signal(sig, interrupted)
    sys.exit(main(sys.argv[1:]))
