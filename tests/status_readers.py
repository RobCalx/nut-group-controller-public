# SPDX-License-Identifier: GPL-2.0-or-later
"""Shared isolated CLI concurrent-reader acceptance probe."""
from concurrent.futures import ThreadPoolExecutor
from threading import Barrier
import time


def concurrent_idle_status(query, snapshot, state, publication, required_lines):
    """Four simultaneous readers across live snapshot replacements.

    The caller must provide a stable, freshly reconciled idle controller
    and isolated private paths. Only the diagnostic snapshot may change.
    """
    def durable_identity(path):
        st = path.stat()
        return (st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, path.read_bytes())

    before = tuple(durable_identity(path) for path in (state, publication))
    first = snapshot.read_bytes()
    ready = Barrier(4, timeout=5)

    def reader():
        ready.wait()
        for _ in range(24):
            result = query()
            if result.returncode != 0 or any(line not in result.stdout.splitlines()
                                            for line in required_lines):
                return f"status returned {result.returncode}: {result.stderr}{result.stdout}"
            time.sleep(0.1)
        return None

    with ThreadPoolExecutor(max_workers=4) as executor:
        errors = list(executor.map(lambda _: reader(), range(4)))
    for error in errors:
        if error is not None:
            print(error, flush=True)
    return (not any(errors) and first != snapshot.read_bytes() and
            before == tuple(durable_identity(path) for path in (state, publication)))
