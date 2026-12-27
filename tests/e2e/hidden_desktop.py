# vim: set ft=python ff=unix fenc=utf-8 ts=4 sw=4 sts=4 et :
"""Python を、利用者に見えない専用のデスクトップで起動する

使い方：python hidden_desktop.py <python の引数>...
起動した Python と、そこから起動するプロセスの窓は、利用者のデスクトップに出ず、前面も奪わない。
標準出力と標準エラー出力は引き継ぎ、終了コードは起動した Python のものを返す。
途中で止めたときも、起動した Python と、そこから起動したプロセスを残さない。
"""

import ctypes
import msvcrt
import os
import subprocess
import sys
from ctypes import wintypes

NAME_PREFIX = "redntfy-e2e-"

GENERIC_ALL = 0x10000000
STARTF_USESTDHANDLES = 0x00000100
INFINITE = 0xFFFFFFFF
UOI_NAME = 2
JOB_OBJECT_EXTENDED_LIMIT_INFORMATION = 9
JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE = 0x00002000

user32 = ctypes.WinDLL("user32", use_last_error=True)
kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)


class StartupInfo(ctypes.Structure):
    """Win32 の STARTUPINFOW"""

    _fields_ = [
        ("cb", wintypes.DWORD),
        ("lpReserved", wintypes.LPWSTR),
        ("lpDesktop", wintypes.LPWSTR),
        ("lpTitle", wintypes.LPWSTR),
        ("dwX", wintypes.DWORD),
        ("dwY", wintypes.DWORD),
        ("dwXSize", wintypes.DWORD),
        ("dwYSize", wintypes.DWORD),
        ("dwXCountChars", wintypes.DWORD),
        ("dwYCountChars", wintypes.DWORD),
        ("dwFillAttribute", wintypes.DWORD),
        ("dwFlags", wintypes.DWORD),
        ("wShowWindow", wintypes.WORD),
        ("cbReserved2", wintypes.WORD),
        ("lpReserved2", ctypes.c_void_p),
        ("hStdInput", wintypes.HANDLE),
        ("hStdOutput", wintypes.HANDLE),
        ("hStdError", wintypes.HANDLE),
    ]


class ProcessInformation(ctypes.Structure):
    """Win32 の PROCESS_INFORMATION"""

    _fields_ = [
        ("hProcess", wintypes.HANDLE),
        ("hThread", wintypes.HANDLE),
        ("dwProcessId", wintypes.DWORD),
        ("dwThreadId", wintypes.DWORD),
    ]


class JobLimits(ctypes.Structure):
    """Win32 の JOBOBJECT_EXTENDED_LIMIT_INFORMATION"""

    _fields_ = [
        ("PerProcessUserTimeLimit", ctypes.c_int64),
        ("PerJobUserTimeLimit", ctypes.c_int64),
        ("LimitFlags", wintypes.DWORD),
        ("MinimumWorkingSetSize", ctypes.c_size_t),
        ("MaximumWorkingSetSize", ctypes.c_size_t),
        ("ActiveProcessLimit", wintypes.DWORD),
        ("Affinity", ctypes.c_size_t),
        ("PriorityClass", wintypes.DWORD),
        ("SchedulingClass", wintypes.DWORD),
        ("IoInfo", ctypes.c_uint64 * 6),
        ("ProcessMemoryLimit", ctypes.c_size_t),
        ("JobMemoryLimit", ctypes.c_size_t),
        ("PeakProcessMemoryUsed", ctypes.c_size_t),
        ("PeakJobMemoryUsed", ctypes.c_size_t),
    ]


for function, result, arguments in (
    (
        user32.CreateDesktopW,
        wintypes.HANDLE,
        [wintypes.LPCWSTR, wintypes.LPCWSTR, ctypes.c_void_p, wintypes.DWORD, wintypes.DWORD, ctypes.c_void_p],
    ),
    (user32.GetThreadDesktop, wintypes.HANDLE, [wintypes.DWORD]),
    (
        user32.GetUserObjectInformationW,
        wintypes.BOOL,
        [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(wintypes.DWORD)],
    ),
    (
        kernel32.CreateProcessW,
        wintypes.BOOL,
        [
            wintypes.LPCWSTR,
            wintypes.LPWSTR,
            ctypes.c_void_p,
            ctypes.c_void_p,
            wintypes.BOOL,
            wintypes.DWORD,
            ctypes.c_void_p,
            wintypes.LPCWSTR,
            ctypes.POINTER(StartupInfo),
            ctypes.POINTER(ProcessInformation),
        ],
    ),
    (kernel32.CreateJobObjectW, wintypes.HANDLE, [ctypes.c_void_p, wintypes.LPCWSTR]),
    (
        kernel32.SetInformationJobObject,
        wintypes.BOOL,
        [wintypes.HANDLE, ctypes.c_int, ctypes.c_void_p, wintypes.DWORD],
    ),
    (kernel32.AssignProcessToJobObject, wintypes.BOOL, [wintypes.HANDLE, wintypes.HANDLE]),
    (kernel32.GetCurrentProcess, wintypes.HANDLE, []),
    (kernel32.WaitForSingleObject, wintypes.DWORD, [wintypes.HANDLE, wintypes.DWORD]),
    (kernel32.GetExitCodeProcess, wintypes.BOOL, [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]),
):
    function.restype = result
    function.argtypes = arguments


def is_hidden() -> bool:
    """このスレッドが専用のデスクトップで動いているか"""
    name = ctypes.create_unicode_buffer(256)
    desktop = user32.GetThreadDesktop(kernel32.GetCurrentThreadId())
    if not user32.GetUserObjectInformationW(desktop, UOI_NAME, name, ctypes.sizeof(name), None):
        raise ctypes.WinError(ctypes.get_last_error())
    return name.value.startswith(NAME_PREFIX)


def run(arguments: list[str]) -> int:
    """Python を専用のデスクトップで起動し、終了を待って終了コードを返す"""
    _end_children_with_this_process()
    desktop = f"{NAME_PREFIX}{os.getpid()}"
    if not user32.CreateDesktopW(desktop, None, None, 0, GENERIC_ALL, None):
        raise ctypes.WinError(ctypes.get_last_error())
    startup = StartupInfo(cb=ctypes.sizeof(StartupInfo), lpDesktop=desktop, dwFlags=STARTF_USESTDHANDLES)
    startup.hStdOutput, startup.hStdError = (_inheritable(stream.fileno()) for stream in (sys.stdout, sys.stderr))
    process = ProcessInformation()
    command = subprocess.list2cmdline([sys.executable, *arguments])
    if not kernel32.CreateProcessW(
        None, command, None, None, True, 0, None, None, ctypes.byref(startup), ctypes.byref(process)
    ):
        raise ctypes.WinError(ctypes.get_last_error())
    kernel32.WaitForSingleObject(process.hProcess, INFINITE)
    exit_code = wintypes.DWORD()
    kernel32.GetExitCodeProcess(process.hProcess, ctypes.byref(exit_code))
    return exit_code.value


def _end_children_with_this_process() -> None:
    """これから起動するプロセスを、このプロセスの終了と同時に終わらせる設定"""
    job = kernel32.CreateJobObjectW(None, None)
    limits = JobLimits(LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE)
    if not (
        job
        and kernel32.SetInformationJobObject(
            job, JOB_OBJECT_EXTENDED_LIMIT_INFORMATION, ctypes.byref(limits), ctypes.sizeof(limits)
        )
        and kernel32.AssignProcessToJobObject(job, kernel32.GetCurrentProcess())
    ):
        raise ctypes.WinError(ctypes.get_last_error())


def _inheritable(descriptor: int) -> int:
    """子プロセスへ引き継げるようにした、ファイル記述子のハンドル"""
    handle = msvcrt.get_osfhandle(descriptor)
    os.set_handle_inheritable(handle, True)
    return handle


if __name__ == "__main__":
    sys.exit(run(sys.argv[1:]))
