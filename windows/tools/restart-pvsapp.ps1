# Restart pvsapp: stop the running copy cleanly ("Stop and exit", so pending rows are
# saved), then start windows\build\pvsapp.exe again in the tray.
#
#   powershell -ExecutionPolicy Bypass -File tools\restart-pvsapp.ps1
#
# The new copy is started with CREATE_BREAKAWAY_FROM_JOB: when this script runs inside a
# Windows job object (some terminals and automation tools put the programs they start in
# one, and end them all when the job closes), pvsapp still runs on its own, as if it had
# been started from its shortcut. If the job doesn't allow that, it starts normally.

$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root "build\pvsapp.exe"
$dir = Split-Path -Parent $exe
if (-not (Test-Path $exe)) { throw "Not found: $exe (run build.bat first)" }

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class PvsappCtl {
    delegate bool EnumProc(IntPtr h, IntPtr l);
    [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc f, IntPtr l);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Ansi)] static extern int GetClassNameA(IntPtr h, StringBuilder s, int n);
    [DllImport("user32.dll")] static extern bool PostMessageA(IntPtr h, uint m, IntPtr w, IntPtr l);

    /* "Stop and exit" (WM_COMMAND 102) to the pvsapp window of process pid */
    public static bool Stop(int pid) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            uint p; GetWindowThreadProcessId(h, out p);
            var sb = new StringBuilder(64); GetClassNameA(h, sb, 64);
            if (p == (uint)pid && sb.ToString() == "pvsapp_window") { found = h; return false; }
            return true;
        }, IntPtr.Zero);
        return found != IntPtr.Zero && PostMessageA(found, 0x111, (IntPtr)102, IntPtr.Zero);
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct STARTUPINFO {
        public int cb; public string lpReserved, lpDesktop, lpTitle;
        public int dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
        public short wShowWindow, cbReserved2; public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError;
    }
    [StructLayout(LayoutKind.Sequential)]
    struct PROCESS_INFORMATION { public IntPtr hProcess, hThread; public int dwProcessId, dwThreadId; }
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern bool CreateProcessW(string app, string cmd, IntPtr pa, IntPtr ta, bool inherit, uint flags,
                                      IntPtr env, string dir, ref STARTUPINFO si, out PROCESS_INFORMATION pi);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);

    /* start minimized (= in the tray), with its own console (= window mode), outside any job if allowed */
    public static int Start(string exe, string dir) {
        var si = new STARTUPINFO();
        si.cb = Marshal.SizeOf(typeof(STARTUPINFO));
        si.dwFlags = 1;              /* STARTF_USESHOWWINDOW */
        si.wShowWindow = 7;          /* SW_SHOWMINNOACTIVE */
        PROCESS_INFORMATION pi;
        string cmd = "\"" + exe + "\"";
        uint flags = 0x10 | 0x01000000;   /* CREATE_NEW_CONSOLE | CREATE_BREAKAWAY_FROM_JOB */
        if (!CreateProcessW(exe, cmd, IntPtr.Zero, IntPtr.Zero, false, flags, IntPtr.Zero, dir, ref si, out pi)) {
            flags = 0x10;                 /* the job doesn't allow breakaway: start normally */
            if (!CreateProcessW(exe, cmd, IntPtr.Zero, IntPtr.Zero, false, flags, IntPtr.Zero, dir, ref si, out pi))
                throw new Exception("CreateProcess failed: error " + Marshal.GetLastWin32Error());
        }
        CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        return pi.dwProcessId;
    }
}
'@

# 1. stop any running copy cleanly (also one started from an older folder: two copies
#    must never collect into the same database)
foreach ($p in Get-Process pvsapp -ErrorAction SilentlyContinue) {
    if ([PvsappCtl]::Stop($p.Id)) { $p.WaitForExit(15000) | Out-Null }
    if (-not $p.HasExited) { Write-Warning "pvsapp (pid $($p.Id)) did not stop; ending it"; Stop-Process -Id $p.Id -Force }
    Write-Host "Stopped pvsapp (pid $($p.Id))"
}

# 2. start the new one
$id = [PvsappCtl]::Start($exe, $dir)
Start-Sleep -Seconds 3
if (Get-Process -Id $id -ErrorAction SilentlyContinue) { Write-Host "Started pvsapp (pid $id), in the tray" }
else { throw "pvsapp exited right after starting; see the log" }
