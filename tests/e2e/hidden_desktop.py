# vim: set ft=python ff=unix fenc=utf-8 ts=4 sw=4 sts=4 et :
"""Python を、利用者に見えない専用のデスクトップで起動する

使い方：python hidden_desktop.py <python の引数>...
起動した Python と、そこから起動するプロセスの窓は、利用者のデスクトップに出ず、前面も奪わない。
標準出力と標準エラー出力は引き継ぎ、終了コードは起動した Python のものを返す。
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


def _inheritable(descriptor: int) -> int:
    """子プロセスへ引き継げるようにした、ファイル記述子のハンドル"""
    handle = msvcrt.get_osfhandle(descriptor)
    os.set_handle_inheritable(handle, True)
    return handle


if __name__ == "__main__":
    sys.exit(run(sys.argv[1:]))
