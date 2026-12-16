"""Measure one-millisecond waits independently of SDL on Windows."""
import ctypes
from ctypes import wintypes
import json
import statistics
import time


def measure(wait):
    samples_ms = []
    for _ in range(1000):
        start = time.perf_counter_ns()
        wait()
        samples_ms.append((time.perf_counter_ns() - start) / 1_000_000)
    return {"samples": len(samples_ms), "median_ms": statistics.median(samples_ms),
            "max_ms": max(samples_ms), "over_100_ms": sum(value > 100 for value in samples_ms)}


def main():
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.Sleep.argtypes = [wintypes.DWORD]
    kernel.Sleep.restype = None
    kernel.CreateWaitableTimerExW.argtypes = [ctypes.c_void_p, wintypes.LPCWSTR,
                                             wintypes.DWORD, wintypes.DWORD]
    kernel.CreateWaitableTimerExW.restype = wintypes.HANDLE
    kernel.SetWaitableTimer.argtypes = [wintypes.HANDLE, ctypes.POINTER(ctypes.c_longlong),
                                      wintypes.LONG, ctypes.c_void_p, ctypes.c_void_p, wintypes.BOOL]
    kernel.SetWaitableTimer.restype = wintypes.BOOL
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.WaitForSingleObject.restype = wintypes.DWORD
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    kernel.CloseHandle.restype = wintypes.BOOL

    results = {"sleep_1ms": measure(lambda: kernel.Sleep(1))}
    timer = kernel.CreateWaitableTimerExW(None, None, 0x2, 0x1F0003)
    if timer:
        due = ctypes.c_longlong(-10_000)

        def wait():
            if not kernel.SetWaitableTimer(timer, ctypes.byref(due), 0, None, None, False):
                raise ctypes.WinError(ctypes.get_last_error())
            if kernel.WaitForSingleObject(timer, 10_000) != 0:
                raise RuntimeError("The native timer did not signal")

        try:
            results["high_resolution_wait_1ms"] = measure(wait)
        finally:
            kernel.CloseHandle(timer)
    else:
        results["high_resolution_wait_error"] = ctypes.get_last_error()
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
